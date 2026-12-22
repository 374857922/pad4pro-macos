/* SPDX-License-Identifier: MIT */
/* The interface of the programs built against NativeAdrenoABI.h, over the same device (Sm8750Gpu/core/GpuLegacy.h). */
#include "GpuRig.h"
#include "NativeAdrenoABI.h"
#include <thread>

/* A program of the old kind; holds is its second connection, for the frames it announces. */
struct Old {
    Rig &rig;
    Client client;
    GpuLegacy::Client main,holds;
    NativeAdrenoAbiDeviceInfo info{};
    uint64_t next;
    Old(Rig &r,const char *name,bool render_server=false):rig(r),client(r,name,render_server),main{client.c,&client.task,false},
        holds{nullptr,&client.task,render_server}
    {
        CHECK(!rig.legacy.open(&main) && !rig.legacy.open(&holds));
        CHECK(!call(NativeAdrenoMethodGetDeviceInfo,nullptr,0,&info,sizeof info));
        next=info.va_start;
    }
    ~Old() {quit();}
    void quit()
    {
        if(!client.c)return;
        rig.legacy.close(&holds);rig.legacy.close(&main);
        client.quit();
    }
    IOReturn call(uint32_t method,const void *in,size_t in_bytes,void *out,size_t out_bytes)
    {
        const IOReturn status=rig.legacy.call(&main,method,in,in_bytes,out,out_bytes);
        rig.settle();
        return status;
    }
    template<class In> IOReturn call(uint32_t method,const In &in) {return call(method,&in,sizeof in,nullptr,0);}
    template<class In,class Out> IOReturn call(uint32_t method,const In &in,Out *out) {return call(method,&in,sizeof in,out,sizeof *out);}
    uint64_t alloc(uint64_t bytes)
    {
        NativeAdrenoAbiBoAllocReply reply{};
        CHECK(!call(NativeAdrenoMethodBoAlloc,NativeAdrenoAbiBoAlloc{bytes,12,0},&reply) && reply.handle && reply.handle<=UINT32_MAX);
        return reply.handle;
    }
    IOReturn map(uint64_t handle,uint64_t iova)
    {
        NativeAdrenoAbiBoMapReply reply{};
        return call(NativeAdrenoMethodBoMap,NativeAdrenoAbiBoMap{handle,iova,3,0,2,0},&reply);
    }
    NativeAdrenoAbiSubmitBuffer ib(uint32_t tag)
    {
        const uint64_t handle=alloc(Page),iova=next;
        next+=Page;
        CHECK(!map(handle,iova));
        IOMemoryDescriptor *memory=rig.legacy.copyMemory(&main,uint32_t(handle));
        CHECK(memory);
        std::memcpy(memory->pages->bytes,&tag,4);
        memory->release();
        return {handle,iova,64};
    }
    IOReturn submit(const NativeAdrenoAbiSubmitBuffer &ib,uint64_t *fence)
    {
        NativeAdrenoAbiSubmit s{};
        s.buffer_count=1;s.buffers[0]=ib;
        NativeAdrenoAbiSubmitReply reply{};
        const IOReturn status=call(NativeAdrenoMethodSubmit,s,&reply);
        *fence=reply.fence;
        return status;
    }
    IOReturn wait(uint64_t fence,uint64_t timeout_ns) {return call(NativeAdrenoMethodWaitFence,NativeAdrenoAbiWaitFence{fence,timeout_ns});}
    IOReturn free(uint64_t handle) {return call(NativeAdrenoMethodBoFree,NativeAdrenoAbiBoFree{handle});}
    uint64_t hold(uint64_t ticket,uint32_t op)
    {
        const struct {uint64_t ticket;uint32_t op,zero;} in={ticket,op,0};
        uint64_t out=0;
        const IOReturn status=rig.legacy.call(&holds,17,&in,sizeof in,&out,sizeof out);
        return status?0:out;
    }
};
using Tags=std::vector<uint32_t>;

static void programs()
{
    Rig rig;
    Old server(rig,"server",true),app(rig,"app"),other(rig,"other");
    CHECK(server.info.flags&NativeAdrenoDeviceRenderServer && !(app.info.flags&NativeAdrenoDeviceRenderServer) && app.info.chip_id==0x44050001);
    CHECK(app.info.va_start+app.info.va_size<=other.info.va_start || other.info.va_start+other.info.va_size<=app.info.va_start);

    /* A program places its objects itself, inside its window. */
    const uint64_t big=app.alloc(4*Page);
    CHECK(app.map(big,other.info.va_start)==kIOReturnBadArgument);
    CHECK(app.map(big,app.info.va_start+app.info.va_size-Page)==kIOReturnBadArgument && app.map(big+100,app.next)==kIOReturnBadArgument);
    CHECK(!app.map(big,app.next) && app.map(big,app.next)!=kIOReturnSuccess);
    CHECK(app.map(app.alloc(Page),app.next+Page)==kIOReturnBusy);
    const uint64_t place=app.next;
    CHECK(rig.reach(place+3*Page,true) && !app.free(big) && !rig.reach(place));
    std::strcpy(reinterpret_cast<char *>(app.client.task.place(0x100000,Page)),"mine");
    NativeAdrenoAbiBoAllocReply imported{};
    CHECK(!app.call(NativeAdrenoMethodBoImport,NativeAdrenoAbiBoImport{0x100000,Page},&imported) && !app.map(imported.handle,place));
    CHECK(!std::strcmp(reinterpret_cast<const char *>(rig.cpu(place)),"mine") && !rig.legacy.copyMemory(&app.main,uint32_t(imported.handle)));
    CHECK(!app.free(imported.handle));

    /* One queue for all of them; everybody but the render server has one job in it at a time. */
    const auto a1=app.ib(1),a2=app.ib(2),o3=other.ib(3),s4=server.ib(4),s5=server.ib(5);
    uint64_t fa=0,fo=0,fs=0,none=0;
    CHECK(!app.submit(a1,&fa) && !server.submit(s4,&fs) && !other.submit(o3,&fo) && !server.submit(s5,&fs));
    CHECK(app.submit(a2,&none)==kIOReturnBusy && app.free(a1.handle)==kIOReturnBusy);
    CHECK(app.wait(fa,0)==kIOReturnTimeout && app.wait(fs+5,0)==kIOReturnBadArgument && app.wait(0,0)==kIOReturnBadArgument);
    CHECK(rig.step() && (rig.device.completed(),true));
    CHECK(!app.wait(fa,0) && !app.submit(a2,&fa));     /* done is done, whatever the driver has still to tidy up */
    rig.run();
    CHECK((rig.ran==Tags{1,4,3,5,2}) && !server.wait(fs,0) && !app.free(a1.handle));
    CHECK(app.submit(o3,&none)==kIOReturnBadArgument); /* another program's commands */

    /* A frame waits for what was submitted before it. */
    GpuSwap swap{};
    uint32_t seq=0;
    CHECK(!server.submit(s4,&fs));
    rig.legacy.capture(&swap);
    CHECK(rig.legacy.wait(swap,a830Now(),9,&seq)==kIOReturnTimeout && seq && rig.wanted==Tags{seq});
    CHECK(!other.submit(o3,&fo) && rig.step());
    rig.interrupt();
    CHECK(!rig.legacy.wait(swap,a830Now(),0,&seq));    /* not for the one after it */
    rig.run();
    /* And for the jobs of a frame the render server announced: until it says they are submitted, then until they are done. */
    const uint64_t ticket=server.hold(0,0);
    CHECK(ticket && !app.hold(0,0) && !server.hold(ticket+1,0));
    rig.legacy.capture(&swap);
    CHECK(rig.legacy.wait(swap,a830Now(),0,&seq)==kIOReturnTimeout);
    CHECK(!server.submit(s5,&fs) && server.hold(ticket,0)==ticket);
    CHECK(rig.legacy.wait(swap,a830Now(),0,&seq)==kIOReturnTimeout);
    const uint64_t later=server.hold(0,0);             /* the next frame's does not matter to this one */
    rig.run();
    CHECK(!rig.legacy.wait(swap,a830Now(),0,&seq) && later>ticket);
    /* The render server dies with one open. */
    rig.legacy.capture(&swap);
    IOReturn status=kIOReturnBusy;
    std::thread display([&] {status=rig.legacy.wait(swap,UINT64_MAX,0,&seq);});
    server.quit();
    display.join();
    CHECK(!status);

    /* A hang shows in its program's status and in nobody else's. */
    NativeAdrenoAbiStatus state{};
    rig.hang_at=2;
    CHECK(!app.submit(a2,&fa) && !other.submit(o3,&fo));
    rig.run();
    rig.recover(true);
    rig.run();
    CHECK(!app.wait(fa,0) && !other.wait(fo,0));
    CHECK(!app.call(NativeAdrenoMethodGetStatus,nullptr,0,&state,sizeof state) && state.faults==1);
    CHECK(!other.call(NativeAdrenoMethodGetStatus,nullptr,0,&state,sizeof state) && !state.faults);

    /* A window is free again once its last object is gone. */
    const uint64_t start=app.info.va_start;
    rig.hang_at=0;
    CHECK(!app.submit(a2,&fa));
    app.quit();
    Old next(rig,"next");
    CHECK(next.info.va_start!=start);
    rig.run();
    Old again(rig,"again");
    CHECK(again.info.va_start==start && rig.faults.empty());

    CHECK(again.call(NativeAdrenoMethodCreateQueue,nullptr,0,nullptr,0)==kIOReturnUnsupported && again.call(99,nullptr,0,nullptr,0)==kIOReturnUnsupported);
    CHECK(again.call(NativeAdrenoMethodSubmit,&state,sizeof state,&state,8)==kIOReturnBadArgument);
    rig.device.halt(true);rig.device.lose();
    CHECK(again.submit(again.ib(8),&fa)==kIOReturnNotResponding);
}

int main()
{
    std::setvbuf(stdout,nullptr,_IONBF,0);
    programs();
    a830HostShutdown();
    if(!failures)std::puts("gpu legacy: ok");
    return failures!=0;
}
