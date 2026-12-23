/* SPDX-License-Identifier: MIT */
#ifndef GPU_TIMELINE_H
#define GPU_TIMELINE_H
#include "GpuPlatform.h"
#include "gpu_abi.h"

/* A connection's shared page as the driver sees it. The slots are written under the completion lock. */
struct GpuSlots {
    GpuPage *page=nullptr;
    uint32_t waiting=0;                                /* threads asleep on this page; also what they sleep on */
    uint64_t used[(GpuPageSlots+63)/64]={};

    int take()
    {
        for(uint32_t i=0;i<GpuPageSlots;++i)
            if(!(used[i/64]>>(i%64)&1)) {used[i/64]|=UINT64_C(1)<<(i%64);return int(i);}
        return -1;
    }
    void give(uint32_t slot) {used[slot/64]&=~(UINT64_C(1)<<(slot%64));}
    void store(uint32_t slot,uint64_t value) {__atomic_store_n(&page->slots[slot],value,__ATOMIC_RELEASE);}
    uint64_t load(uint32_t slot) const {return __atomic_load_n(&page->slots[slot],__ATOMIC_ACQUIRE);}
    /* After a store. The fence orders it before the look at waiting, as a waiter counts itself before it looks at the slot. */
    void wake()
    {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if(__atomic_load_n(&waiting,__ATOMIC_RELAXED))a830Wakeup(&waiting);
    }
};

/* Where a timeline's value shows in one connection, whose handles of it share the slot. */
struct GpuView {
    GpuSlots *slots=nullptr;
    uint32_t slot=0,handles=0;
    GpuView *next=nullptr,**at=nullptr;                /* at: what points here */

    void link(GpuView *&list) {at=&list;next=list;if(next)next->at=&next;list=this;}
    void unlink() {*at=next;if(next)next->at=at;}
};

/* When the GPU did a job: since is when it last had nothing to do before it, so the time up to done went into this job and the ones right
 * before it. mach_absolute_time. */
struct GpuRun {uint32_t seq;uint64_t since,done;};

/* A value that only grows: a queue's jobs done, or an event's signalled value. Counted by its handles, its queue, the jobs that name it
 * and the surfaces it wrote last. */
struct GpuTimeline {
    uint32_t references=1;
    uint64_t value=0;                                  /* written under the completion lock */
    uint64_t promised=0;                               /* what the work already on the ring will bring it to */
    GpuView *views=nullptr;                            /* under the completion lock */
    uint32_t waiting=0;                                /* threads of the kernel asleep on it, as GpuSlots::waiting */
    /* Of a queue. */
    uint64_t submitted=0;                              /* the value of its newest job */
    uint32_t on_ring=0;
    GpuView faults{};                                  /* where the newest job skipped shows; under the completion lock */
    GpuRun run{};                                      /* of the job that brought it to value; under the completion lock */

    void retain() {__atomic_fetch_add(&references,1,__ATOMIC_RELAXED);}
    void release() {if(__atomic_sub_fetch(&references,1,__ATOMIC_ACQ_REL)==0)delete this;}
    uint64_t reached() const {return __atomic_load_n(&value,__ATOMIC_ACQUIRE);}
    /* Under the completion lock. */
    void advance(uint64_t to)
    {
        if(to<=value)return;
        __atomic_store_n(&value,to,__ATOMIC_RELEASE);
        for(GpuView *v=views;v;v=v->next) {v->slots->store(v->slot,to);v->slots->wake();}
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if(__atomic_load_n(&waiting,__ATOMIC_RELAXED))a830Wakeup(&waiting);
    }
};
struct GpuMoment {GpuTimeline *timeline=nullptr;uint64_t value=0;};
#endif
