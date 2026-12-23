/* SPDX-License-Identifier: MIT */
#ifndef A830_IDLE_H
#define A830_IDLE_H
#include <stddef.h>
#include <stdint.h>

/* What an idle GPU costs. After idleMs without work it goes into its full slumber (A830PowerState P1): CX collapsed, the GMU's votes dropped
 * through its RSC's sleep. While it runs, the GMU votes its GX, CX and DDR; the votes of this processor (apps DRV-2) are the panel's and
 * everybody else's here (UFS and MDP have none of their own):
 *   DDR: what the panel reads at 120 Hz twice over, as the fetch is bursty and the CPU copies frames into the framebuffer;
 *   CX and MX at NOM_L1: the lit panel holds MMCX there (the MDP at 575 MHz) and CX is its parent on SM8750; UFS at HS-G5, USB and PCIe Gen3
 *     need NOM, a GPU waking from its slumber less (the GMU's 650 MHz: SVS). */
enum : uint32_t {A830PanelRailVlvl=0x140};

struct A830IdleConfig {
    uint32_t idleMs=1000;      /* sm8750-gpu-idle-ms */
    uint32_t windowMs=250;     /* the DCVS window while nothing runs; a submission wakes the DCVS anyway */
    uint8_t ddrLevel=5;        /* sm8750-gpu-idle-ddr: the panel's DDR bus level (the board computes the default) */
};

/* The display scanout's DDR floor: the lowest level of the bus table (kBps, ascending) holding the scanout's read rate (width x height x
 * bytesPerPixel x hz) times marginPermille / 1000; the top level when none does. *scanoutKbps (may be null) gets the scanout's own rate. */
static inline uint8_t A830IdleScanoutLevel(const uint32_t *kbps,uint8_t levels,uint32_t width,uint32_t height,uint32_t bytesPerPixel,
    uint32_t hz,uint32_t marginPermille,uint32_t *scanoutKbps)
{
    const uint64_t rate=uint64_t(width)*height*bytesPerPixel*hz/1000;   /* kBps */
    const uint64_t need=rate*marginPermille/1000;
    if(scanoutKbps)*scanoutKbps=rate>0xffffffffu?0xffffffffu:uint32_t(rate);
    if(!kbps || !levels)return 0;
    for(uint8_t level=0;level<levels;++level)
        if(kbps[level]>=need)return level;
    return uint8_t(levels-1);
}

/* Which transitions get a console line of their own: the first 8, then every 10th, 100th, ...; the rest go into the minute's summary. */
static inline bool A830IdleLogged(uint32_t count)
{
    if(count<=8)return count!=0;
    uint64_t mark=1;
    while(mark<count)mark*=10;
    return mark==count;
}

/* One transition, or the minute's summary, for the console; the board prints it (adreno830_board_idle_event). */
enum A830IdleEventKind : uint8_t {
    A830IdleEventFloor,     /* S10: the boot's votes went to the panel's (result 0) or could not (the Sm8750Rpmh status) */
    A830IdleEventSlumber,   /* the entry took us, after ms of quiet */
    A830IdleEventWake,      /* asleep for ms, the wake (what the first submission waited) took us */
    A830IdleEventSummary,   /* the last ms: slumbers, wakes, maxWakeUs */
};
struct A830IdleEvent {
    uint8_t kind;
    uint32_t count;               /* the transition's own count since the boot */
    uint64_t ms;
    uint32_t us;
    uint32_t ddrLevel,ddrKbps;    /* the host DDR vote after it */
    uint32_t cxVlvl,mxVlvl;       /* the host rails after it */
    int32_t result;
    uint32_t slumbers,wakes,maxWakeUs;
};

#ifdef __cplusplus
extern "C" {
#endif
/* Board hooks (board/Sm8750GpuBoard.cpp, Sm8750Gpu.cpp); weak defaults in Adreno830Start.cpp. */
void adreno830_board_idle(A830IdleConfig *config);
void adreno830_board_idle_event(const A830IdleEvent *event);
#ifdef __cplusplus
}
#endif
#endif
