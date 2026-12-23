/* SPDX-License-Identifier: MIT */
/* GpuDevice's memory: what programs make and share, and when its pages are the GPU's. */
#include "GpuDevice.h"
#include <IOKit/IOLib.h>

namespace {
enum : uint32_t {IdleTicks=2};                         /* a surface unused for a whole tick */
constexpr GpuAccess kSharedPages={ArmSmmu4KRead|ArmSmmu4KWrite,true};
constexpr uint64_t pageUp(uint64_t bytes) {return (bytes+GpuPageSize-1)&~uint64_t(GpuPageSize-1);}
}

/* ---- buffers */

IOReturn GpuDevice::charge(uint64_t bytes,bool render_server)
{
    for(bool swept=false;;swept=true) {
        {
            GpuHeld held(lock_);
            const uint64_t kept=render_server?0:config_.render_reserve;
            if(wired_+bytes+kept<=config_.info.budget_bytes) {wired_+=bytes;return kIOReturnSuccess;}
        }
        if(swept)return kIOReturnNoResources;
        sweep();                                       /* what was closed a moment ago may be all that is missing */
    }
}
void GpuDevice::refund(GpuConnection *c,uint64_t bytes)
{
    GpuHeld held(lock_);
    wired_-=bytes;c->bytes-=bytes;
}
GpuBuffer *GpuDevice::newBuffer(GpuConnection *c)
{
    auto *b=new GpuBuffer;
    if(!b)return nullptr;
    b->owner=c;b->range.owner=c->id;
    GpuHeld held(lock_);
    ++c->references;
    return b;
}
IOReturn GpuDevice::back(GpuBuffer *b)
{
    IOReturn status=b->memory.wired()?kIOReturnSuccess:b->memory.wire();
    if(!status && (status=config_.space->map(&b->range,b->memory,b->access)))b->memory.unwire();
    GpuHeld held(lock_);
    if(status)wired_-=b->memory.bytes();else b->owner->bytes+=b->memory.bytes();
    return status;
}
void GpuDevice::unback(GpuBuffer *b)
{
    config_.space->unmap(&b->range);
    b->memory.unwire();
    refund(b->owner,b->memory.bytes());
}
void GpuDevice::destroy(GpuBuffer *b)
{
    if(b->cpu)config_.services.unmap(b->cpu);
    if(b->range.mapped)unback(b);
    config_.space->release(&b->range);
    b->memory.release();
    {
        GpuHeld held(lock_);
        dropLocked(b->owner);
    }
    delete b;
}
IOReturn GpuDevice::createBo(GpuConnection *c,void *task,const GpuBoCreate &request,GpuBoCreated *out)
{
    *out={};
    if(request.source==GpuBoSurface)
        return request.bytes || request.flags || request.object>UINT32_MAX?kIOReturnBadArgument:
            importSurface(c,task,uint32_t(request.object),out);
    const bool made=request.source==GpuBoNew;
    const unsigned allowed=made?GpuBoCached|GpuBoNoCpu|GpuBoGpuReadOnly|GpuBoUnbacked:unsigned(GpuBoGpuReadOnly);
    if(request.source>GpuBoPages || request.flags&~allowed || !request.bytes || request.bytes>GpuMemoryMaxBytes ||
        (made?request.object!=0:request.object%GpuPageSize || request.bytes%GpuPageSize))return kIOReturnBadArgument;
    if(lost())return kIOReturnNotResponding;
    const uint64_t bytes=pageUp(request.bytes);
    const bool backed=!(request.flags&GpuBoUnbacked),cached=!made || request.flags&GpuBoCached;
    IOReturn status=backed?charge(bytes,c->render_server):kIOReturnSuccess;
    if(status)return status;
    GpuBuffer *b=newBuffer(c);
    if(!b)status=kIOReturnNoMemory;
    else {
        b->made=made;
        b->access={ArmSmmu4KRead|(request.flags&GpuBoGpuReadOnly?0u:unsigned(ArmSmmu4KWrite)),cached};
        status=made?b->memory.create(bytes,config_.output_bits,cached):b->memory.importTask(task,request.object,bytes,config_.output_bits);
        if(!status)status=config_.space->reserve(&b->range,bytes);
    }
    if(status) {
        if(backed) {GpuHeld held(lock_);wired_-=bytes;}
    } else if(!backed)b->wanted=b->applied=GpuPurge::Empty;
    else status=back(b);
    if(!status && made && !(request.flags&GpuBoNoCpu) &&
        !(b->cpu=config_.services.map(b->memory.descriptor(),task,cached,&out->cpu)))status=kIOReturnNoMemory;
    if(!status) {
        GpuHeld held(lock_);
        out->handle=c->closed?0:addHandleLocked(c,GpuHandleEntry::Buffer,b);
        if(!out->handle)status=kIOReturnNoResources;
    }
    if(status) {
        if(b)destroy(b);
        bury();
        *out={};
        return status;
    }
    out->iova=b->range.iova;out->bytes=bytes;
    return kIOReturnSuccess;
}
void GpuDevice::whenIdleLocked(GpuBuffer *b)
{
    GpuConnection *c=b->owner;
    b->after=c->submitted;
    if(b->queued)return;
    b->queued=true;b->next=nullptr;
    *c->idle_last=b;c->idle_last=&b->next;
}
IOReturn GpuDevice::setBoState(GpuConnection *c,const GpuBoState &request,uint32_t *before)
{
    if(request.zero || request.state>GpuBoEmpty)return kIOReturnBadArgument;
    const auto state=GpuPurge(request.state);
    const auto buffer=[&] {
        GpuHandleEntry *e=entryLocked(c,request.handle,1u<<GpuHandleEntry::Buffer);
        return e && e->buffer->made?e->buffer:nullptr;
    };
    uint64_t charged=0;
    if(state==GpuPurge::Keep) {
        {
            GpuHeld held(lock_);
            GpuBuffer *b=buffer();
            if(b && b->applied!=GpuPurge::Keep)charged=b->memory.bytes();
        }
        if(const IOReturn status=charged?charge(charged,c->render_server):kIOReturnSuccess)return status;
    }
    IOReturn status=kIOReturnSuccess;
    {
        GpuHeld pages(pages_);                         /* no buffer goes away and no state is applied meanwhile */
        GpuBuffer *b;
        {
            GpuHeld held(lock_);
            b=buffer();
            if(b) {
                *before=uint32_t(b->wanted);
                b->wanted=state;
                if(state!=GpuPurge::Keep && b->applied==GpuPurge::Keep)whenIdleLocked(b);
            } else status=kIOReturnBadArgument;
        }
        if(b && b->applied!=GpuPurge::Keep) {
            if(b->memory.purge(state)==GpuPurge::Empty)*before=GpuBoEmpty;
            if(state!=GpuPurge::Keep)b->applied=state;
            else {
                status=back(b);
                charged=0;
                if(status) {b->memory.purge(b->applied);b->wanted=b->applied;}
                else b->applied=GpuPurge::Keep;
            }
        }
    }
    if(charged) {GpuHeld held(lock_);wired_-=charged;}
    a830CallEnter(sweeper_);
    return status;
}

/* ---- surfaces */

IOReturn GpuDevice::importSurface(GpuConnection *c,void *task,uint32_t id,GpuBoCreated *out)
{
    const GpuServices &services=config_.services;
    void *surface=nullptr;
    IOMemoryDescriptor *memory=nullptr;
    uint64_t offset=0,bytes=0;
    if(!services.surface(task,id,&surface,&memory,&offset,&bytes))return kIOReturnNotFound;
    const uint64_t into=offset%GpuPageSize;
    IOReturn status=kIOReturnSuccess;
    {
        GpuHeld held(lock_);
        GpuSurface *s=surfaces_;
        while(s && s->surface!=surface)s=s->next;
        if(!s && !(s=new GpuSurface))status=kIOReturnNoMemory;
        if(!status && !s->surface) {
            status=s->memory.import(memory,offset-into,pageUp(into+bytes),config_.output_bits);
            if(!status)status=config_.space->reserve(&s->range,s->memory.bytes());
            if(!status && !(s->watch=services.surface_watch(surface))) {config_.space->release(&s->range);status=kIOReturnNoMemory;}
            if(status) {s->memory.release();delete s;}
            else {s->surface=surface;surface=nullptr;s->next=surfaces_;surfaces_=s;}
        }
        if(!status) {
            ++s->handles;
            out->handle=c->closed?0:addHandleLocked(c,GpuHandleEntry::Surface,s);
            out->iova=s->range.iova+into;out->bytes=bytes;
            if(!out->handle) {--s->handles;status=kIOReturnNoResources;}
        }
    }
    if(surface)services.surface_done(surface,nullptr);
    if(status)a830CallEnter(sweeper_);
    return status;
}
/* Under pages_. */
IOReturn GpuDevice::pin(GpuSurface *s)
{
    if(s->wired)return kIOReturnSuccess;
    IOReturn status=s->memory.wire();
    if(!status && (status=config_.space->map(&s->range,s->memory,kSharedPages)))s->memory.unwire();
    if(status)return status;
    GpuHeld held(lock_);
    s->wired=true;
    wired_+=s->memory.bytes();surface_bytes_+=s->memory.bytes();
    return kIOReturnSuccess;
}
void GpuDevice::unpin(GpuSurface *s)
{
    config_.space->unmap(&s->range);
    s->memory.unwire();
    s->memory.settlePurge();
    GpuHeld held(lock_);
    wired_-=s->memory.bytes();surface_bytes_-=s->memory.bytes();
}
void GpuDevice::destroy(GpuSurface *s)
{
    if(s->range.mapped)unpin(s);
    config_.space->release(&s->range);
    s->memory.release();
    if(s->written.timeline)s->written.timeline->release();
    config_.services.surface_done(s->surface,s->watch);
    delete s;
}
IOReturn GpuDevice::waitMoment(const GpuMoment &moment,uint64_t deadline,GpuRun *run)
{
    const IOReturn status=sleep(&moment.timeline->waiting,nullptr,deadline,[&] {return moment.timeline->reached()>=moment.value;});
    GpuRun last;
    if(!status && scheduler_.ran(moment,&last) && last.done>run->done)*run=last;
    return status;
}
IOReturn GpuDevice::waitSurface(const void *surface,uint64_t deadline,GpuRun *run)
{
    GpuMoment written;
    {
        GpuHeld held(lock_);
        const GpuSurface *s=surfaces_;
        while(s && s->surface!=surface && s->watch!=surface)s=s->next;
        if(!s || !s->written.timeline)return kIOReturnSuccess;
        written=s->written;written.timeline->retain();
    }
    const IOReturn status=waitMoment(written,deadline,run);
    written.timeline->release();
    return status;
}

/* ---- giving back */

void GpuDevice::sweep()
{
    {
        GpuHeld pages(pages_);
        for(;;) {
            GpuBuffer *b=nullptr;
            {
                GpuHeld held(lock_);
                for(GpuConnection *c=connections_;c && !b;c=c->next)if(c->idle && c->idle->after<=doneUpTo(c)) {
                    b=c->idle;
                    c->idle=b->next;
                    if(!c->idle)c->idle_last=&c->idle;
                    b->queued=false;
                }
            }
            if(!b)break;
            if(b->closed)destroy(b);
            else if(b->wanted!=GpuPurge::Keep && b->applied==GpuPurge::Keep) {unback(b);b->memory.purge(b->wanted);b->applied=b->wanted;}
        }
        for(;;) {
            GpuSurface *gone=nullptr,*cold=nullptr;
            {
                GpuHeld held(lock_);
                for(GpuSurface **at=&surfaces_;*at;at=&(*at)->next) {
                    GpuSurface *s=*at;
                    if(s->jobs)continue;
                    if(!s->handles) {gone=s;*at=s->next;break;}
                    if(s->wired && ticks_-s->idle_since>=IdleTicks) {cold=s;s->wired=false;s->jobs=1;break;}
                }
            }
            if(gone)destroy(gone);
            else if(cold) {
                unpin(cold);
                GpuHeld held(lock_);
                if(!--cold->jobs)cold->idle_since=ticks_;
            } else break;
        }
    }
    bury();
}
void GpuDevice::tick()
{
    if(!started_)return;
    __atomic_fetch_add(&ticks_,1,__ATOMIC_RELAXED);
    a830CallEnter(sweeper_);
}
void GpuDevice::sweepCall(void *self,void *)
{
    auto *device=static_cast<GpuDevice *>(self);
    if(device->scheduler_.complete())device->retired();
    device->sweep();
}
