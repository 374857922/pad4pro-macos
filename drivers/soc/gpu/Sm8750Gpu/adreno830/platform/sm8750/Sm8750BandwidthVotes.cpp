/* SPDX-License-Identifier: MIT */
#include "Sm8750BandwidthVotes.h"

Sm8750BandwidthRate Sm8750BandwidthVotes::needOf(unsigned user) const
{
    const uint64_t need=__atomic_load_n(&needs_[user],__ATOMIC_SEQ_CST);
    return {uint32_t(need>>32),uint32_t(need)};
}
Sm8750BandwidthRate Sm8750BandwidthVotes::wanted() const
{
    uint64_t average=0;
    uint32_t peak=LowestPeak;
    for(unsigned user=0;user<SM8750_BANDWIDTH_USERS;++user) {
        const Sm8750BandwidthRate need=needOf(user);
        average+=need.average;
        if(need.peak>peak)peak=need.peak;
    }
    return {average<UINT32_MAX?uint32_t(average):UINT32_MAX,peak};
}
IOReturn Sm8750BandwidthVotes::start(const Sm8750RpmhIo *drv2,const Sm8750RpmhResources *resources)
{
    if(!sending_.init() || !lock_.init() || !(now_=a830CallAllocate(call,this)) || !(later_=a830CallAllocate(call,this)))
        return kIOReturnNoMemory;
    Sm8750RpmhHostInit(&host_,drv2,resources);
    hold_=a830NsToAbs(uint64_t(HoldMs)*1000000);
    return change(Running)?kIOReturnIOError:kIOReturnSuccess;
}

/* Under lock_: what is needed now against what is voted. More counts at once; less from when it began, by the most needed since. */
void Sm8750BandwidthVotes::lookLocked(uint64_t now,Sm8750BandwidthRate want)
{
    vote_=most(vote_,want);
    if(want==vote_)low_=false;
    else if(low_)high_=most(high_,want);
    else {low_=true;low_since_=now;high_=want;}
}
void Sm8750BandwidthVotes::need(unsigned user,Sm8750BandwidthRate rate)
{
    const uint64_t need=uint64_t(rate.average)<<32|rate.peak;
    if(user>=SM8750_BANDWIDTH_USERS || __atomic_load_n(&needs_[user],__ATOMIC_RELAXED)==need)return;
    __atomic_store_n(&needs_[user],need,__ATOMIC_SEQ_CST);
    /* change() counts it when it comes before that. */
    if(__atomic_load_n(&state_,__ATOMIC_SEQ_CST)!=Running)return;
    const uint64_t now=a830Now();
    bool more,less;
    {
        GpuHeld held(lock_);
        const Sm8750BandwidthRate before=vote_;
        const bool low=low_;
        lookLocked(now,wanted());
        more=!(vote_==before);less=low_ && !low;
    }
    if(more)a830CallEnter(now_);
    else if(less)a830CallEnterDelayed(later_,now+hold_);
}

/* Under lock_. */
bool Sm8750BandwidthVotes::nextLocked(uint64_t now,Sm8750BandwidthRate *send)
{
    if(state_==Boot)return false;
    if(state_==Running && low_ && now-low_since_>=hold_) {
        vote_=high_;low_=false;
        lookLocked(now,wanted());
    }
    *send=state_==Parked?parked_:vote_;
    return !sent_valid_ || !(*send==report_.sent);
}
int Sm8750BandwidthVotes::settle()
{
    if(__atomic_load_n(&state_,__ATOMIC_ACQUIRE)==Boot)return Sm8750RpmhOk;
    GpuHeld sending(sending_);
    int status=Sm8750RpmhOk;
    bool again;
    uint64_t at=0;
    for(Sm8750BandwidthRate rate;;) {
        {
            GpuHeld held(lock_);
            again=nextLocked(a830Now(),&rate);
            if(!again || status) {
                /* A vote that failed is tried again as if less were needed. */
                at=again?a830Now()+hold_:low_since_+hold_;
                again=again || (state_==Running && low_);
                break;
            }
        }
        status=Sm8750RpmhHostDdr(&host_,rate.average,rate.peak);
        GpuHeld held(lock_);
        if(status)++report_.failed;
        else {
            if(sent_valid_)++(most(rate,report_.sent)==rate?report_.raised:report_.lowered);
            report_.sent=rate;
        }
        sent_valid_=!status;
    }
    if(again)a830CallEnterDelayed(later_,at);
    return status;
}

/* ---- the system's sleep */

int Sm8750BandwidthVotes::change(State state)
{
    {
        GpuHeld held(lock_);
        __atomic_store_n(&state_,state,__ATOMIC_SEQ_CST);
        if(state==Running) {vote_=wanted();low_=false;}
    }
    return settle();
}
int Sm8750BandwidthVotes::park(bool scanning)
{
    if(__atomic_load_n(&state_,__ATOMIC_ACQUIRE)==Boot)return Sm8750RpmhOk;
    {
        GpuHeld held(lock_);
        parked_=scanning?most(needOf(SM8750_BANDWIDTH_DISPLAY),{0,LowestPeak}):Sm8750BandwidthRate{};
    }
    return change(Parked);
}
int Sm8750BandwidthVotes::unpark()
{
    return __atomic_load_n(&state_,__ATOMIC_ACQUIRE)==Parked?change(Running):int(Sm8750RpmhOk);
}
Sm8750BandwidthVotes::Report Sm8750BandwidthVotes::report()
{
    if(__atomic_load_n(&state_,__ATOMIC_ACQUIRE)==Boot)return {};
    GpuHeld held(lock_);
    Report r=report_;
    r.parked=state_==Parked;
    return r;
}

/* Drivers may speak before the GPU runs and its constructors did. */
static constinit Sm8750BandwidthVotes votes;
Sm8750BandwidthVotes &Sm8750Bandwidth() {return votes;}
extern "C" void sm8750_bandwidth(unsigned user,uint32_t average_kbps,uint32_t peak_kbps) {votes.need(user,{average_kbps,peak_kbps});}
extern "C" int sm8750_bandwidth_settle(void) {return votes.settle();}
