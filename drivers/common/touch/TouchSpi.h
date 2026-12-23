// SPDX-License-Identifier: BSD-2-Clause-Patent
// A SPI mode 0 bus on four TLMM pins, driven from the calling thread. The driver sets the pins up and puts them back.
#pragma once
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <Sm8750Irq.h>
#include "TouchSpiTiming.h"

namespace sm8750touch {

// One pin's register page: CTL, IO, INTR_CFG and INTR_STATUS in words 0 to 3.
struct Pin {
    IOMemoryMap *map;
    volatile uint32_t *regs;
    uint32_t control, output, intr;   // as found
    bool open(unsigned n, bool readOnly = false) {
        constexpr uint32_t base = sm8750irq::tlmm::kBase, stride = sm8750irq::tlmm::kStride;
        auto *mem = IODeviceMemory::withRange(base + n * stride, stride);
        map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache | (readOnly ? kIOMapReadOnly : 0)) : nullptr;
        OSSafeReleaseNULL(mem);
        if (!map) return false;
        regs = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
        control = regs[0]; output = regs[1] & 2; intr = regs[2];
        return true;
    }
    // The GPIO function without a pull. Bits 11 and 12: a pin another subsystem can own is taken for this one.
    void configure(unsigned drive, bool out) {
        regs[0] = (control & ~0x3ffu) | (drive << 6) | (unsigned(out) << 9) |
                  ((control & (1u << 11)) ? (1u << 12) : 0u);
    }
    void restore() { regs[1] = output; regs[0] = control; }
    bool high() const { return regs[1] & 1u; }
    void set(bool high) {
        regs[1] = high ? 2 : 0;
        __builtin_arm_dsb(0xf);
    }
    void setRaw(bool high) { regs[1] = high ? 2 : 0; }
};

struct SpiBus {
    enum : unsigned { kMiso, kMosi, kClock, kSelect };
    Pin pin[4]{};
    uint64_t halfCycleTicks = 2;

    void setRate(unsigned maxHz) {
        uint64_t cntfrq = 0;
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(cntfrq));
        halfCycleTicks = spiHalfCycleTicks(cntfrq, maxHz);
    }

    // Mode 0: bound both clock phases independently via inline cntvct_el0 (+1 tick guarantees >= halfCycleNs).
    static inline uint64_t readCntvct() {
        uint64_t v;
        __asm__ volatile("isb\n mrs %0, cntvct_el0" : "=r"(v) :: "memory");
        return v;
    }
    // ARM DDI 0487 B2.3.4 / B2.7.2 / D11.2.2: Device-nGnRnE orders LDR MISO behind STR CLK, and
    // a control dependency on the loaded value followed by ISB orders MRS CNTVCT_EL0 strictly
    // after the load completes without a separate DSB SY.
    static inline uint64_t readCntvctAfter(uint32_t dep) {
        uint64_t v;
        __asm__ volatile(
            "cbz %w1, 1f\n"
            "1:\n"
            "isb\n"
            "mrs %0, cntvct_el0"
            : "=&r"(v)
            : "r"(dep)
            : "memory");
        return v;
    }
    // For edges only the controller samples. Device-nGnRnE writes reach the TLMM in order, and it takes one in 56 ns, more than the
    // 41.7 ns half cycle of 12 MHz, so edges that queue up on the way stay far enough apart; a DSB for each costs 506 ns (both
    // measured on an OPD2413 with cntvct_el0).
    void waitHalfCycleQueued() const {
        const uint64_t start = readCntvct();
        while (readCntvct() - start < halfCycleTicks) {}
    }
    void waitHalfCycle() const {
        __builtin_arm_dsb(0xf);
        waitHalfCycleQueued();
    }
    void waitHalfCycleAfterLoad(uint32_t dep) const {
        const uint64_t start = readCntvctAfter(dep);
        while (readCntvct() - start < halfCycleTicks) {}
    }

    // TouchSpiTiming.h's operations: Rx where received bits are sampled, Tx where only the controller samples.
    struct Rx {
        SpiBus *bus;
        void setMosi(bool high) const { bus->pin[kMosi].setRaw(high); }
        void setClk(bool high) const { bus->pin[kClock].setRaw(high); }
        uint32_t readMiso() const { return bus->pin[kMiso].regs[1]; }
        void paceLow() const { bus->waitHalfCycle(); }
        void paceHigh() const { bus->waitHalfCycle(); }
        void paceHighAfterLoad(uint32_t dep) const { bus->waitHalfCycleAfterLoad(dep); }
    };
    struct Tx : Rx {
        void paceLow() const { bus->waitHalfCycleQueued(); }
        void paceHigh() const { bus->waitHalfCycleQueued(); }
    };
    void begin() { pin[kSelect].set(false); IODelay(2); }
    void end() { waitHalfCycle(); pin[kSelect].set(true); IODelay(2); }
};

}  // namespace sm8750touch
