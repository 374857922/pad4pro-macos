/* SPDX-License-Identifier: MIT */
#include "GpuLegacy.h"
#include "NativeAdrenoABI.h"
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <string.h>

namespace {
/* The aperture below GpuPoolStart: the render server's window up to 32 GiB, then 64 of 5.5 GiB. */
constexpr uint64_t kFirst=0x20000000,kRender=UINT64_C(32)<<30,kEach=UINT64_C(5632)<<20;
static_assert(kRender+64*kEach==GpuPoolStart);

enum : uint32_t {HoldTakeOrEnd,HoldAbandon,HoldNoteSync};
struct HoldCall {uint64_t ticket;uint32_t op,zero;};

/* The exact records of each method; what is not here is not served. */
struct Shape {uint16_t in,out;bool served;};
const Shape kShapes[]={{},
    {0,sizeof(NativeAdrenoAbiParams),true},
    {sizeof(NativeAdrenoAbiBoAlloc),sizeof(NativeAdrenoAbiBoAllocReply),true},
    {sizeof(NativeAdrenoAbiBoMap),sizeof(NativeAdrenoAbiBoMapReply),true},
    {sizeof(NativeAdrenoAbiBoFree),0,true},
    {sizeof(NativeAdrenoAbiSubmit),sizeof(NativeAdrenoAbiSubmitReply),true},
    {sizeof(NativeAdrenoAbiWaitFence),0,true},
    {0,sizeof(NativeAdrenoAbiTimestamp),true},
    {0,sizeof(NativeAdrenoAbiStatus),true},
    {},{},{},{},                                       /* metadata and queues */
    {sizeof(NativeAdrenoAbiBoCpuMap),sizeof(NativeAdrenoAbiBoCpuMapReply),true},
    {sizeof(NativeAdrenoAbiBoCpuUnmap),0,true},
    {0,sizeof(NativeAdrenoAbiDeviceInfo),true},
    {sizeof(NativeAdrenoAbiBoImport),sizeof(NativeAdrenoAbiBoAllocReply),true},
    {sizeof(HoldCall),sizeof(uint64_t),true}};
enum : uint32_t {MethodHold=17};
static_assert(sizeof kShapes/sizeof kShapes[0]==MethodHold+1);
}

uint64_t GpuLegacy::windowStart(uint32_t window) {return window?kRender+(window-1)*kEach:kFirst;}

IOReturn GpuLegacy::start(GpuDevice *device)
{
    device_=device;
    return (queue_=new GpuTimeline)?kIOReturnSuccess:kIOReturnNoMemory;
}
IOReturn GpuLegacy::open(Client *client)
{
    GpuConnection *c=client->connection;
    if(!c)return kIOReturnSuccess;
    GpuHeld held(device_->lock_);
    bool taken[Windows]={};
    for(const GpuConnection *other=device_->connections_;other;other=other->next)if(other!=c && other->window)taken[other->window-1]=true;
    for(uint32_t w=c->render_server?0:1;w<Windows;++w)if(!taken[w]) {c->window=w+1;return kIOReturnSuccess;}
    return kIOReturnNoResources;
}
void GpuLegacy::close(Client *client)
{
    {
        GpuHeld held(device_->lock_);
        endHoldsLocked(client,0);
    }
    wake();
}

/* ---- buffers: made without an address, wired and mapped by BoMap */

GpuBuffer *GpuLegacy::bufferLocked(GpuConnection *c,uint64_t handle)
{
    GpuHandleEntry *e=handle && handle<=c->capacity?&c->handles[handle-1]:nullptr;
    return e && e->kind==GpuHandleEntry::Buffer?e->buffer:nullptr;
}
IOReturn GpuLegacy::addBuffer(GpuConnection *c,GpuBuffer *b,IOReturn made,uint64_t *handle)
{
    IOReturn status=made;
    if(!status) {
        GpuHeld held(device_->lock_);
        *handle=c->closed?0:uint32_t(device_->addHandleLocked(c,GpuHandleEntry::Buffer,b));
        if(!*handle)status=kIOReturnNoResources;
    }
    if(status) {device_->destroy(b);device_->bury();}
    return status;
}
IOReturn GpuLegacy::map(GpuConnection *c,const NativeAdrenoAbiBoMap &request)
{
    if(!(request.permissions&1) || request.permissions>3 || request.reserved)return kIOReturnBadArgument;
    uint64_t bytes=0;
    {
        GpuHeld held(device_->lock_);
        const GpuBuffer *b=bufferLocked(c,request.handle);
        if(!b)return kIOReturnBadArgument;
        bytes=b->memory.bytes();
    }
    const uint32_t window=c->window-1;
    const uint64_t start=windowStart(window),end=windowStart(window+1);
    if(request.iova<start || request.iova>end || bytes>end-request.iova)return kIOReturnBadArgument;
    IOReturn status=device_->charge(bytes,c->render_server);
    if(status)return status;
    GpuHeld pages(device_->pages_);
    GpuBuffer *b;
    {
        GpuHeld held(device_->lock_);
        b=bufferLocked(c,request.handle);
    }
    status=!b?kIOReturnBadArgument:device_->config_.space->reserveAt(&b->range,request.iova,bytes);
    if(!status) {
        if(!(request.permissions&2))b->access.permissions&=~unsigned(ArmSmmu4KWrite);
        status=device_->back(b);
        if(status)device_->config_.space->release(&b->range);
    } else {
        GpuHeld held(device_->lock_);
        device_->wired_-=bytes;
    }
    return status;
}
IOReturn GpuLegacy::free(GpuConnection *c,uint64_t handle)
{
    {
        GpuHeld pages(device_->pages_);
        GpuBuffer *b;
        {
            GpuHeld held(device_->lock_);
            if(!(b=bufferLocked(c,handle)))return kIOReturnBadArgument;
            for(GpuJob *job=c->first;job;job=job->later)for(unsigned i=0;queue_->reached()<job->value && i<job->ibs;++i)
                if(job->ib()[i].iova-b->range.iova<b->range.bytes)return kIOReturnBusy;
            c->handles[handle-1].kind=GpuHandleEntry::None;
            if(handle-1<c->free_from)c->free_from=size_t(handle-1);
        }
        device_->destroy(b);
    }
    device_->bury();
    return kIOReturnSuccess;
}

/* ---- jobs */

IOReturn GpuLegacy::submit(GpuConnection *c,const NativeAdrenoAbiSubmit &request,uint64_t *fence)
{
    const uint32_t count=request.buffer_count;
    if(!count || count>NativeAdrenoAbiMaxBuffers || request.reserved || request.queue)return kIOReturnBadArgument;
    GpuJob *job=GpuDevice::newJob(count,0,0,0);
    if(!job)return kIOReturnNoMemory;
    IOReturn status=kIOReturnSuccess;
    {
        GpuHeld held(device_->lock_);
        if(device_->lost_ || c->closed)status=kIOReturnNotResponding;
        /* One at a time but for the render server, so nobody fills the one queue in front of its frame. */
        else if(!c->render_server && c->last && queue_->reached()<c->last->value)status=kIOReturnBusy;
        for(uint32_t i=0;!status && i<count;++i) {
            const NativeAdrenoAbiSubmitBuffer &ib=request.buffers[i];
            if(!ib.bytes || ib.bytes%4 || ib.bytes/4>GpuDevice::MaxIbDwords || ib.iova%4 || !bufferLocked(c,ib.handle) ||
                !device_->config_.space->readable(c->id,ib.iova,ib.bytes))status=kIOReturnBadArgument;
            job->ib()[i]={ib.iova,uint32_t(ib.bytes/4),0};
        }
        if(!status) {
            job->queue=queue_;queue_->retain();
            *fence=uint32_t(device_->enqueueLocked(c,job,nullptr));
        }
    }
    if(status) {GpuDevice::deleteJob(job);return status;}
    device_->drive();
    device_->config_.services.submitted(device_->config_.services.context);
    return kIOReturnSuccess;
}
IOReturn GpuLegacy::waitFence(GpuConnection *c,uint64_t fence,uint64_t timeout_ns)
{
    uint64_t value;
    {
        GpuHeld held(device_->lock_);
        const uint32_t behind=uint32_t(queue_->submitted)-uint32_t(fence);
        if(fence>UINT32_MAX || !fence || behind>INT32_MAX || behind>=queue_->submitted)return kIOReturnBadArgument;
        value=queue_->submitted-behind;
    }
    const IOReturn status=device_->sleep(&queue_->waiting,&c->closed,a830DeadlineAfterNs(timeout_ns),[&] {return queue_->reached()>=value;});
    return status==kIOReturnAborted?kIOReturnNotResponding:status;
}

/* ---- the display's holds */

void GpuLegacy::endHoldsLocked(const Client *client,uint64_t ticket)
{
    for(Hold &h:holds_)if(h.open && h.owner==client && (!ticket || h.ticket==ticket)) {
        h.value=queue_->submitted;
        __atomic_store_n(&h.open,false,__ATOMIC_RELEASE);
    }
}
void GpuLegacy::wake()
{
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if(__atomic_load_n(&waiting_,__ATOMIC_RELAXED))a830Wakeup(&waiting_);
}
IOReturn GpuLegacy::hold(Client *client,uint64_t ticket,uint32_t op,uint64_t *out)
{
    if(!client->display)return kIOReturnNotPrivileged;
    *out=ticket;
    if(op==HoldNoteSync)return kIOReturnSuccess;
    if(op>HoldNoteSync || (op==HoldAbandon && !ticket))return kIOReturnBadArgument;
    {
        GpuHeld held(device_->lock_);
        if(!ticket) {
            Hold &h=holds_[next_ticket_%Holds];
            if(h.open)return kIOReturnSuccess;         /* no ticket: the commit waits until its work is submitted */
            h.ticket=*out=next_ticket_++;h.owner=client;
            __atomic_store_n(&h.open,true,__ATOMIC_RELEASE);
            return kIOReturnSuccess;
        }
        const Hold &h=holds_[ticket%Holds];
        if(!h.open || h.ticket!=ticket || h.owner!=client)return kIOReturnNotFound;
        endHoldsLocked(client,ticket);
    }
    wake();
    return kIOReturnSuccess;
}
void GpuLegacy::capture(GpuSwap *swap)
{
    GpuHeld held(device_->lock_);
    *swap={0,queue_->submitted};
    for(const Hold &h:holds_)if(h.open && h.ticket>swap->ticket)swap->ticket=h.ticket;
}
IOReturn GpuLegacy::wait(const GpuSwap &swap,uint64_t deadline,uint64_t wanted,uint32_t *seq)
{
    const uint64_t patience=a830DeadlineAfterNs(uint64_t(HoldMs)*1000000);
    const IOReturn status=device_->sleep(&waiting_,nullptr,patience<deadline?patience:deadline,[&] {
        for(const Hold &h:holds_)if(__atomic_load_n(&h.open,__ATOMIC_ACQUIRE) && h.ticket<=swap.ticket)return false;
        return true;
    });
    if(status)return status;
    uint64_t value=swap.value;
    uint32_t job_seq=0;
    {
        GpuHeld held(device_->lock_);
        for(const Hold &h:holds_)if(!h.open && h.ticket && h.ticket<=swap.ticket && h.value>value)value=h.value;
        if(queue_->reached()>=value)return kIOReturnSuccess;
        for(const GpuConnection *c=device_->connections_;c;c=c->next)for(const GpuJob *job=c->first;job;job=job->later)
            if(job->queue==queue_ && job->value==value)job_seq=job->seq;
    }
    const GpuServices &services=device_->config_.services;
    if(job_seq) {
        *seq=job_seq;
        if(wanted)services.wanted(services.context,job_seq,wanted);
    }
    return device_->sleep(&queue_->waiting,nullptr,deadline,[&] {return queue_->reached()>=value;});
}

/* ---- the calls */

IOMemoryDescriptor *GpuLegacy::copyMemory(Client *client,uint32_t token)
{
    if(!client->connection)return nullptr;
    GpuHeld held(device_->lock_);
    const GpuBuffer *b=bufferLocked(client->connection,token);
    if(!b || !b->made)return nullptr;             /* an import's owner has its own mapping */
    b->memory.descriptor()->retain();
    return b->memory.descriptor();
}
IOReturn GpuLegacy::call(Client *client,uint32_t method,const void *in,size_t in_bytes,void *out,size_t out_bytes)
{
    if(method>MethodHold || !kShapes[method].served)return kIOReturnUnsupported;
    if(in_bytes!=kShapes[method].in || out_bytes!=kShapes[method].out)return kIOReturnBadArgument;
    const auto request=[in]<class T>(T *v) {memcpy(v,in,sizeof *v);};
    const auto reply=[out](const auto &v) {memcpy(out,&v,sizeof v);return kIOReturnSuccess;};
    if(method==MethodHold) {
        HoldCall h;
        request(&h);
        uint64_t ticket=0;
        const IOReturn status=h.zero?kIOReturnBadArgument:hold(client,h.ticket,h.op,&ticket);
        return status?status:reply(ticket);
    }
    GpuConnection *c=client->connection;
    if(!c)return kIOReturnUnsupported;
    const GpuDeviceConfig &config=device_->config_;
    const uint64_t start=windowStart(c->window-1),bytes=windowStart(c->window)-start;
    switch(method) {
    case NativeAdrenoMethodQuery:
        return reply(NativeAdrenoAbiParams{NativeAdrenoAbiVersion,39,config.output_bits,NativeAdrenoParamsHostImport,
            bytes<GpuMemoryMaxBytes?bytes:uint64_t(GpuMemoryMaxBytes)});
    case NativeAdrenoMethodGetDeviceInfo: {
        const GpuInfo &i=config.info;
        return reply(NativeAdrenoAbiDeviceInfo{i.chip_id,i.gmem_bytes,i.gmem_base,i.uche_trap_base,start,bytes,i.highest_bank_bit,
            i.ubwc_swizzle,i.macrotile_mode,i.ubwc_version,uint32_t(NativeAdrenoDeviceClientIova|NativeAdrenoDeviceCachedCoherent|
            (c->render_server?NativeAdrenoDeviceRenderServer:0)),0});
    }
    case NativeAdrenoMethodGetTimestamp: {
        GpuHeld held(device_->lock_);
        return reply(NativeAdrenoAbiTimestamp{device_->gpu_epoch_+(a830Now()-device_->cpu_epoch_)});
    }
    case NativeAdrenoMethodGetStatus: {
        GpuHeld held(device_->lock_);
        return reply(NativeAdrenoAbiStatus{uint64_t(c->skipped)+(device_->lost_?1:0),0});
    }
    case NativeAdrenoMethodBoAlloc:
    case NativeAdrenoMethodBoImport: {
        const bool made=method==NativeAdrenoMethodBoAlloc;
        NativeAdrenoAbiBoAlloc alloc{};
        NativeAdrenoAbiBoImport import{};
        if(made)request(&alloc);else request(&import);
        if(alloc.contiguous || (made && (alloc.align_log2<12 || alloc.align_log2>24)))return kIOReturnBadArgument;
        GpuBuffer *b=device_->newBuffer(c);
        if(!b)return kIOReturnNoMemory;
        b->made=made;
        b->access={ArmSmmu4KRead|ArmSmmu4KWrite,!made};
        NativeAdrenoAbiBoAllocReply handle{};
        const IOReturn status=addBuffer(c,b,made?b->memory.create(alloc.bytes,config.output_bits,false):
            b->memory.importTask(client->task,import.address,import.bytes,config.output_bits),&handle.handle);
        return status?status:reply(handle);
    }
    case NativeAdrenoMethodBoMap: {
        NativeAdrenoAbiBoMap map_request;
        request(&map_request);
        const IOReturn status=map(c,map_request);
        return status?status:reply(NativeAdrenoAbiBoMapReply{map_request.iova});
    }
    case NativeAdrenoMethodBoFree: {
        NativeAdrenoAbiBoFree free_request;
        request(&free_request);
        return free(c,free_request.handle);
    }
    case NativeAdrenoMethodBoCpuMap: {
        NativeAdrenoAbiBoCpuMap map_request;
        request(&map_request);
        GpuHeld held(device_->lock_);
        const GpuBuffer *b=bufferLocked(c,map_request.handle);
        return b && b->made?reply(NativeAdrenoAbiBoCpuMapReply{uint32_t(map_request.handle),0,b->memory.bytes()}):kIOReturnBadArgument;
    }
    case NativeAdrenoMethodSubmit: {
        auto *submission=IONewData(NativeAdrenoAbiSubmit,1);
        if(!submission)return kIOReturnNoMemory;
        request(submission);
        NativeAdrenoAbiSubmitReply fence{};
        const IOReturn status=submit(c,*submission,&fence.fence);
        IODeleteData(submission,NativeAdrenoAbiSubmit,1);
        return status?status:reply(fence);
    }
    case NativeAdrenoMethodWaitFence: {
        NativeAdrenoAbiWaitFence wait_request;
        request(&wait_request);
        return waitFence(c,wait_request.fence,wait_request.timeout_ns);
    }
    default:                                           /* BoCpuUnmap: the mapping is the task's own */
        return kIOReturnSuccess;
    }
}
