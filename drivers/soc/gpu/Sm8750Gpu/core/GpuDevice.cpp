/* SPDX-License-Identifier: MIT */
#include "GpuDevice.h"
#include <IOKit/IOLib.h>
#include <string.h>

template<class T> static T read(const uint8_t *&at) {T v;memcpy(&v,at,sizeof v);at+=sizeof v;return v;}

IOReturn GpuDevice::start(const GpuDeviceConfig &config)
{
    config_=config;
    if(!pages_.init() || !lock_.init() || !scheduler_.init(config.ring) || !(sweeper_=a830CallAllocate(sweepCall,this)) ||
        !(worker_=a830CallAllocate(workCall,this)))
        return kIOReturnNoMemory;
    __atomic_store_n(&started_,true,__ATOMIC_RELEASE);
    return kIOReturnSuccess;
}

/* ---- connections */

GpuConnection *GpuDevice::open(GpuPage *page,void *page_owner,int pid,const char *name,bool render_server)
{
    auto *c=new GpuConnection;
    if(!c)return nullptr;
    c->pid=pid;c->render_server=render_server;c->page_owner=page_owner;c->slots.page=page;
    snprintf(c->name,sizeof c->name,"%s",name);
    GpuHeld held(lock_);
    c->id=next_id_++;
    page->lost=lost_;page->clock_zero=clock_zero_;
    c->next=connections_;connections_=c;
    return c;
}
void GpuDevice::close(GpuConnection *c)
{
    {
        GpuHeld held(lock_);
        __atomic_store_n(&c->closed,true,__ATOMIC_RELEASE);
        scheduler_.eachPending([c](GpuJob *job) {if(job->owner==c)job->skipped=true;});
        for(size_t i=0;i<c->capacity;++i)if(c->handles[i].kind)dropHandleLocked(c,c->handles[i]);
        c->slots.wake();
    }
    a830CallEnter(sweeper_);
    drive();
}
void GpuDevice::forget(GpuConnection *c)
{
    {
        GpuHeld held(lock_);
        dropLocked(c);
    }
    bury();
}
void GpuDevice::dropLocked(GpuConnection *c)
{
    if(--c->references)return;
    GpuConnection **at=&connections_;
    while(*at!=c)at=&(*at)->next;
    *at=c->next;
    c->next=buried_;buried_=c;
}
void GpuDevice::bury()
{
    GpuConnection *dead;
    {
        GpuHeld held(lock_);
        dead=buried_;buried_=nullptr;
    }
    while(GpuConnection *c=dead) {
        dead=c->next;
        config_.services.page_done(c->page_owner);
        delete[] c->handles;
        delete c;
    }
}

/* ---- handles */

GpuHandleEntry *GpuDevice::entryLocked(GpuConnection *c,uint64_t handle,unsigned kinds)
{
    const uint32_t index=uint32_t(handle)-1;
    if(index>=c->capacity)return nullptr;
    GpuHandleEntry &e=c->handles[index];
    return e.generation==uint32_t(handle>>32) && (kinds>>e.kind&1) && e.kind?&e:nullptr;
}
uint64_t GpuDevice::addHandleLocked(GpuConnection *c,GpuHandleEntry::Kind kind,void *object)
{
    size_t i=c->free_from;
    while(i<c->capacity && c->handles[i].kind)++i;
    if(i==c->capacity) {
        const size_t capacity=i?2*i:256;
        GpuHandleEntry *wider=capacity<=MaxHandles?new GpuHandleEntry[capacity]:nullptr;
        if(!wider)return 0;
        {
            /* The timelines' views are in the entries: they move with them. */
            GpuHeld held(scheduler_.completion());
            for(size_t k=0;k<i;++k) {
                wider[k]=c->handles[k];
                if(!wider[k].view.slots)continue;
                GpuView **at=&wider[k].timeline->views;
                while(*at!=&c->handles[k].view)at=&(*at)->next;
                *at=&wider[k].view;
            }
        }
        delete[] c->handles;
        c->handles=wider;c->capacity=capacity;
    }
    c->free_from=i+1;
    GpuHandleEntry &e=c->handles[i];
    e.kind=kind;++e.generation;e.buffer=static_cast<GpuBuffer *>(object);
    return uint64_t(e.generation)<<32|(i+1);
}
IOReturn GpuDevice::addTimelineLocked(GpuConnection *c,GpuTimeline *t,GpuHandleEntry::Kind kind,uint64_t *handle,uint32_t *slot)
{
    const int taken=c->slots.take();
    if(taken<0)return kIOReturnNoResources;
    if(!(*handle=addHandleLocked(c,kind,t))) {c->slots.give(uint32_t(taken));return kIOReturnNoResources;}
    *slot=uint32_t(taken);
    GpuView &view=entryLocked(c,*handle,~0u)->view;
    GpuHeld held(scheduler_.completion());
    c->slots.store(*slot,t->value);
    view={&c->slots,*slot,t->views};
    t->views=&view;
    return kIOReturnSuccess;
}
void GpuDevice::dropHandleLocked(GpuConnection *c,GpuHandleEntry &e)
{
    const GpuHandleEntry::Kind kind=e.kind;
    if(kind==GpuHandleEntry::Buffer) {e.buffer->closed=true;whenIdleLocked(e.buffer);}
    if(kind==GpuHandleEntry::Surface)--e.surface->handles;
    if(kind==GpuHandleEntry::Queue || kind==GpuHandleEntry::Event) {
        GpuTimeline *t=e.timeline;
        {
            GpuHeld held(scheduler_.completion());
            GpuView **at=&t->views;
            while(*at!=&e.view)at=&(*at)->next;
            *at=e.view.next;
            c->slots.store(e.view.slot,UINT64_MAX);    /* whoever waits for it is done waiting */
            c->slots.give(e.view.slot);
            if(kind==GpuHandleEntry::Queue) {c->slots.give(t->faults.slot);t->faults={};}
        }
        c->slots.wake();
        t->release();
    }
    e.kind=GpuHandleEntry::None;e.view={};
    const size_t index=size_t(&e-c->handles);
    if(index<c->free_from)c->free_from=index;
}
IOReturn GpuDevice::closeHandle(GpuConnection *c,uint64_t handle)
{
    {
        GpuHeld held(lock_);
        GpuHandleEntry *e=entryLocked(c,handle,~0u);
        if(!e)return kIOReturnBadArgument;
        dropHandleLocked(c,*e);
    }
    a830CallEnter(sweeper_);
    return kIOReturnSuccess;
}

/* ---- timelines */

IOReturn GpuDevice::createQueue(GpuConnection *c,GpuQueueCreated *out)
{
    *out={};
    auto *t=new GpuTimeline;
    if(!t)return kIOReturnNoMemory;
    GpuHeld held(lock_);
    const int fault=c->closed?-1:c->slots.take();
    IOReturn status=fault<0?kIOReturnNoResources:addTimelineLocked(c,t,GpuHandleEntry::Queue,&out->handle,&out->value_slot);
    if(status) {
        if(fault>=0)c->slots.give(uint32_t(fault));
        delete t;
        return status;
    }
    out->fault_slot=uint32_t(fault);
    c->slots.store(out->fault_slot,0);
    GpuHeld completion(scheduler_.completion());
    t->faults={&c->slots,out->fault_slot,nullptr};
    return kIOReturnSuccess;
}
IOReturn GpuDevice::createEvent(GpuConnection *c,GpuTimeline *shared,uint64_t initial,GpuEventCreated *out)
{
    *out={};
    GpuTimeline *t=shared;
    if(t)t->retain();
    else if((t=new GpuTimeline))t->value=t->promised=initial;
    else return kIOReturnNoMemory;
    IOReturn status;
    {
        GpuHeld held(lock_);
        status=c->closed?kIOReturnAborted:addTimelineLocked(c,t,GpuHandleEntry::Event,&out->handle,&out->value_slot);
    }
    if(status)t->release();
    return status;
}
GpuTimeline *GpuDevice::copyEvent(GpuConnection *c,uint64_t handle)
{
    GpuHeld held(lock_);
    GpuHandleEntry *e=entryLocked(c,handle,1u<<GpuHandleEntry::Event);
    if(!e)return nullptr;
    e->timeline->retain();
    return e->timeline;
}
IOReturn GpuDevice::signal(GpuConnection *c,const GpuPoint &point)
{
    GpuTimeline *t=copyEvent(c,point.handle);
    if(!t)return kIOReturnBadArgument;
    {
        GpuHeld held(scheduler_.completion());
        t->advance(point.value);
    }
    t->release();
    drive();
    return kIOReturnSuccess;
}

IOReturn GpuDevice::wait(GpuConnection *c,const void *input,size_t bytes)
{
    const auto *at=static_cast<const uint8_t *>(input);
    if(bytes<sizeof(GpuWait))return kIOReturnBadArgument;
    const auto request=read<GpuWait>(at);
    if(!request.count || request.flags&~GpuWaitAny || bytes!=sizeof request+request.count*uint64_t(sizeof(GpuPoint)))
        return kIOReturnBadArgument;
    struct Slot {uint32_t slot;uint64_t value;};
    Slot few[8],*slots=request.count<=8?few:IONewData(Slot,request.count);
    if(!slots)return kIOReturnNoMemory;
    IOReturn status=kIOReturnSuccess;
    {
        GpuHeld held(lock_);
        for(uint32_t i=0;i<request.count;++i) {
            const auto point=read<GpuPoint>(at);
            const GpuHandleEntry *e=entryLocked(c,point.handle,1u<<GpuHandleEntry::Queue|1u<<GpuHandleEntry::Event);
            if(!e) {status=kIOReturnBadArgument;break;}
            slots[i]={e->view.slot,point.value};
        }
    }
    if(!status)status=sleep(&c->slots.waiting,&c->closed,request.deadline,[&] {
        uint32_t reached=0;
        for(uint32_t i=0;i<request.count;++i)reached+=c->slots.load(slots[i].slot)>=slots[i].value;
        return request.flags&GpuWaitAny?reached!=0:reached==request.count;
    });
    if(slots!=few)IODeleteData(slots,Slot,request.count);
    return status;
}

/* ---- jobs */

GpuJob *GpuDevice::newJob(size_t ibs,size_t surfaces,size_t waits,size_t signals)
{
    auto *job=static_cast<GpuJob *>(IOMallocZero(GpuJob::bytes(ibs,surfaces,waits,signals)));   /* its defaults are zeros */
    if(!job)return nullptr;
    job->ibs=uint16_t(ibs);job->surfaces=uint16_t(surfaces);job->waits=uint16_t(waits);job->signals=uint16_t(signals);
    return job;
}
void GpuDevice::deleteJob(GpuJob *job) {IOFree(job,GpuJob::bytes(job->ibs,job->surfaces,job->waits,job->signals));}

/* Fills the job from the caller's arrays and takes a reference on everything it names; what is null was not reached. access receives how
 * each surface is used. */
IOReturn GpuDevice::resolveLocked(GpuConnection *c,GpuJob *job,const GpuSubmit &request,const uint8_t *at,uint32_t *access)
{
    if(lost_)return kIOReturnNotResponding;
    const GpuHandleEntry *queue=entryLocked(c,request.queue,1u<<GpuHandleEntry::Queue);
    if(c->closed || !queue)return kIOReturnBadArgument;
    job->queue=queue->timeline;job->queue->retain();
    for(unsigned i=0;i<request.ibs;++i) {
        const auto ib=job->ib()[i]=read<GpuIb>(at);
        if(ib.zero || !ib.dwords || ib.dwords>MaxIbDwords || ib.iova%4 || !config_.space->readable(c->id,ib.iova,ib.dwords*UINT64_C(4)))
            return kIOReturnBadArgument;
    }
    for(unsigned i=0;i<request.surfaces;++i) {
        const auto use=read<GpuSurfaceUse>(at);
        const GpuHandleEntry *e=entryLocked(c,use.bo,1u<<GpuHandleEntry::Surface);
        if(!e || use.zero || !use.access || use.access&~unsigned(GpuSurfaceRead|GpuSurfaceWrite))return kIOReturnBadArgument;
        access[i]=use.access;
        job->surface()[i]=e->surface;++e->surface->jobs;
    }
    const auto moments=[&](GpuMoment *out,unsigned count,unsigned kinds) {
        for(unsigned i=0;i<count;++i) {
            const auto point=read<GpuPoint>(at);
            const GpuHandleEntry *e=entryLocked(c,point.handle,kinds);
            if(!e)return false;
            out[i]={e->timeline,point.value};e->timeline->retain();
        }
        return true;
    };
    return moments(job->wait()+request.surfaces,request.waits,1u<<GpuHandleEntry::Queue|1u<<GpuHandleEntry::Event) &&
        moments(job->signal(),request.signals,1u<<GpuHandleEntry::Event)?kIOReturnSuccess:kIOReturnBadArgument;
}
/* Its place in the line, behind the writes of the surfaces it names. */
uint64_t GpuDevice::enqueueLocked(GpuConnection *c,GpuJob *job,const uint32_t *access)
{
    job->owner=c;++c->references;
    job->context=c->id;job->pid=c->pid;
    job->value=++job->queue->submitted;
    job->serial=++c->submitted;
    job->earlier=c->last;
    if(c->last)c->last->later=job;else c->first=job;
    c->last=job;
    for(unsigned i=0;i<job->surfaces;++i) {
        const GpuMoment &written=job->surface()[i]->written;
        if(written.timeline && written.timeline->reached()<written.value) {job->wait()[i]=written;written.timeline->retain();}
    }
    for(unsigned i=0;i<job->surfaces;++i)if(access[i]&GpuSurfaceWrite) {
        GpuSurface *s=job->surface()[i];
        job->queue->retain();
        if(s->written.timeline)s->written.timeline->release();
        s->written={job->queue,job->value};
    }
    for(unsigned i=0;i<job->surfaces;++i)if(GpuSurface *s=job->surface()[i];s->pages!=GpuSurfacePages::Wired) {++job->cold;askLocked(s,c->render_server);}
    scheduler_.add(job);
    return job->value;
}
void GpuDevice::letGoLocked(GpuJob *job)
{
    for(unsigned i=0;i<job->surfaces;++i)if(GpuSurface *s=job->surface()[i]) {
        if(!--s->jobs)s->idle_since=ticks_;
    }
    for(unsigned i=0;i<unsigned(job->waits)+job->signals;++i)if(GpuTimeline *t=job->wait()[i].timeline)t->release();
    if(job->queue)job->queue->release();
}
IOReturn GpuDevice::submit(GpuConnection *c,const void *input,size_t bytes,uint64_t *value)
{
    const uint64_t began=a830Now();
    const auto *at=static_cast<const uint8_t *>(input);
    if(bytes<sizeof(GpuSubmit) || bytes>GpuMaxInput)return kIOReturnBadArgument;
    const auto request=read<GpuSubmit>(at);
    if(bytes!=sizeof request+request.ibs*sizeof(GpuIb)+request.surfaces*sizeof(GpuSurfaceUse)+
        (size_t(request.waits)+request.signals)*sizeof(GpuPoint))return kIOReturnBadArgument;
    GpuJob *job=newJob(request.ibs,request.surfaces,size_t(request.surfaces)+request.waits,request.signals);
    uint32_t few[16],*access=request.surfaces<=16?few:IONewData(uint32_t,request.surfaces);
    IOReturn status=job && access?kIOReturnSuccess:kIOReturnNoMemory;
    if(!status) {
        GpuHeld held(lock_);
        status=resolveLocked(c,job,request,at,access);
        if(status)letGoLocked(job);
        else {job->marking=true;*value=enqueueLocked(c,job,access);}
    }
    const uint64_t placed=a830Now();
    if(!status) {
        /* After the job counts as their last write, so that a lock which takes a mark off waits for it. */
        for(unsigned i=0;i<job->surfaces;++i)if(access[i]&GpuSurfaceWrite)config_.services.surface_written(job->surface()[i]->watch);
        __atomic_store_n(&job->marking,false,__ATOMIC_RELEASE);
    } else if(job)deleteJob(job);
    if(access && access!=few)IODeleteData(access,uint32_t,request.surfaces);
    if(status)return status;
    const uint64_t marked=a830Now();
    /* The caller goes on with its next frame while a surface's pages come or the GPU wakes. */
    if(config_.services.awake(config_.services.context))drive();
    else a830CallEnter(worker_);
    config_.services.submitted(config_.services.context);
    const uint64_t done=a830Now();
    const auto us=[](uint64_t ticks) {return uint32_t(a830AbsToNs(ticks)/1000);};
    if(const uint32_t took=us(done-began);submits_.add(took)) {
        GpuHeld held(lock_);
        if(took>submits_.longest) {
            submits_.longest=took;
            longest_[0]=us(placed-began);longest_[1]=us(marked-placed);longest_[2]=us(done-marked);
        }
    }
    return kIOReturnSuccess;
}
void GpuDevice::drive()
{
    if(!scheduler_.pending())return;
    const GpuServices &services=config_.services;
    if(services.acquire(services.context))return;      /* whatever ends that calls retired() */
    IOReturn status;
    {
        GpuHeld held(lock_);
        config_.space->settle();
        status=scheduler_.place();
    }
    services.release(services.context);
    if(status)services.ring_failed(services.context);
}
void GpuDevice::retireLocked(GpuJob *job)
{
    GpuConnection *c=job->owner;
    if(job->earlier)job->earlier->later=job->later;else c->first=job->later;
    if(job->later)job->later->earlier=job->earlier;else c->last=job->earlier;
    letGoLocked(job);
    deleteJob(job);
    dropLocked(c);
}
void GpuDevice::retired()
{
    if(!started_)return;
    scheduler_.complete();
    bool work=false;
    for(GpuJob *done=scheduler_.takeDone();done;) {
        GpuHeld held(lock_);
        for(unsigned batch=0;done && batch<16;++batch) {
            GpuJob *job=done;
            done=job->next;
            work=true;
            retireLocked(job);
        }
    }
    drive();
    if(work)a830CallEnter(sweeper_);
    bury();
}

/* ---- recovery */

void GpuDevice::halt(bool halted)
{
    if(!started_)return;
    GpuHeld held(lock_);
    scheduler_.halt(halted);
}
uint32_t GpuDevice::rewind(bool blame,uint32_t *replayed)
{
    *replayed=0;
    if(!started_)return 0;
    GpuHeld held(lock_);
    const GpuJob *culprit=scheduler_.rewind(blame,replayed);
    if(culprit) {
        char line[96];
        snprintf(line,sizeof line,"recovery: skipped the job of %s[%d], %u run again",culprit->owner->name,culprit->pid,*replayed);
        config_.services.log(line);
    }
    return culprit?1:0;
}
void GpuDevice::lose()
{
    __atomic_store_n(&lost_,true,__ATOMIC_RELEASE);
    if(!started_)return;
    config_.services.log("DEVICE LOST: no recovery brought the GPU back; every program's waits end");
    GpuHeld held(lock_);
    for(GpuConnection *c=connections_;c;c=c->next) {
        __atomic_store_n(&c->slots.page->lost,1u,__ATOMIC_RELEASE);
        c->slots.wake();
    }
    for(GpuSurface *s=surfaces_;s;s=s->next)if(s->written.timeline)a830Wakeup(&s->written.timeline->waiting);
}
void GpuDevice::faulted(uint64_t iova)
{
    if(!started_)return;
    const uint32_t owner=config_.space->ownerAt(iova);
    GpuHeld held(lock_);
    uint32_t mark=1;
    ++faults_;
    while(mark<faults_)mark*=10;
    if(mark!=faults_)return;                           /* the 1st, 10th, 100th, ... */
    const GpuConnection *c=connections_;
    while(c && (!owner || c->id!=owner))c=c->next;
    char line[96];
    snprintf(line,sizeof line,"page fault %u at %#llx: %s[%d]",faults_,static_cast<unsigned long long>(iova),c?c->name:"nobody's",c?c->pid:0);
    config_.services.log(line);
}
void GpuDevice::setClock(uint64_t gpu,uint64_t cpu)
{
    if(!started_)return;
    GpuHeld held(lock_);
    const uint64_t zero=cpu-a830NsToAbs(GpuTicksToNs(gpu));
    if(clocks_++) {clock_drift_=int64_t(zero-clock_zero_);clock_span_=cpu-clock_at_;}
    clock_zero_=zero;clock_at_=cpu;
    for(GpuConnection *c=connections_;c;c=c->next)__atomic_store_n(&c->slots.page->clock_zero,zero,__ATOMIC_RELEASE);
}

size_t GpuDevice::describe(char *out,size_t size)
{
    size_t used=0;
    const auto line=[&](const char *format,auto... values) {
        const int n=snprintf(out+used,size-used,format,values...);
        if(n>0)used+=size_t(n)<size-used?size_t(n):size-used-1;
    };
    out[0]=0;
    if(!started_)return 0;
    GpuHeld held(lock_);
    unsigned surfaces=0,wired=0;
    for(const GpuSurface *s=surfaces_;s;s=s->next) {++surfaces;wired+=s->pages==GpuSurfacePages::Wired;}
    line("wired %llu MiB of %llu, surfaces %u wired %u %llu MiB, tables %llu KiB, faults %u%s\n",
        static_cast<unsigned long long>(wired_>>20),static_cast<unsigned long long>(config_.info.budget_bytes>>20),surfaces,wired,
        static_cast<unsigned long long>(surface_bytes_>>20),static_cast<unsigned long long>(config_.space->tableBytes()>>10),faults_,
        lost_?", LOST":"");
    const auto times=[&](const char *what,GpuTimes &t) {
        const uint32_t *n=t.counts;
        line("%s: %u under 50 us, %u under 200, %u under 1000, %u under 5000, %u longer; longest since the last look %u us\n",what,n[0],n[1],n[2],
            n[3],n[4],t.longest);
        t.longest=0;
    };
    const uint64_t drift=a830AbsToNs(uint64_t(clock_drift_<0?-clock_drift_:clock_drift_))/1000;
    line("clocks: paired %u times, last %llu ms ago; the pair before was %s%llu us off after %llu ms\n",clocks_,
        static_cast<unsigned long long>(a830AbsToNs(a830Now()-clock_at_)/1000000),clock_drift_<0?"-":"",static_cast<unsigned long long>(drift),
        static_cast<unsigned long long>(a830AbsToNs(clock_span_)/1000000));
    times("surfaces' pages",arrivals_);
    times("submissions",submits_);
    line("  of that %u for its place in the line, %u for the surfaces' marks, %u for the ring\n",longest_[0],longest_[1],longest_[2]);
    longest_[0]=longest_[1]=longest_[2]=0;
    for(const GpuConnection *c=connections_;c;c=c->next)
        line("%s[%d]%s %llu MiB, jobs %llu unfinished %llu\n",c->name,c->pid,c->closed?" closed":"",
            static_cast<unsigned long long>(c->bytes>>20),static_cast<unsigned long long>(c->submitted),
            static_cast<unsigned long long>(c->submitted-doneUpTo(c)));
    return used;
}
