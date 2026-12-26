// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for the NT36536 display sleep/wake, cascade firmware reload,
// and edge-latched GPIO162 state machine (including regression coverage for
// resting-low GPIO162 with bias-disable per sm8750-erhai.dts).
#include "TouchWake.h"
#include "TouchDoubleTap.h"
#include <assert.h>
#include <stdint.h>

namespace {

struct FakeTouchHw {
    bool firmwareAlive = true;
    bool reloadOk = true;
    bool gpioRestingLow = true;   // Physical GPIO162 rests LOW between falling-edge pulses!
    unsigned pendingEdges = 0;    // Latched falling edges visible via TLMM kCfgRawStatus INTR_STATUS
    bool raceEdgeAfterDrain = false;  // Latched right after drain clears, before/at armIrq
    bool nextFrameRecovery = false;
    bool irqArmed = false;
    unsigned sleepCalls = 0;
    unsigned syncCalls = 0;
    unsigned checkCalls = 0;
    unsigned reloadCalls = 0;
    unsigned frameReads = 0;
    unsigned maskClearCalls = 0;
    unsigned armCalls = 0;

    void onSleep()
    {
        irqArmed = false;
        ++sleepCalls;
    }

    void syncPen() { ++syncCalls; }

    bool checkFirmwareAlive()
    {
        ++checkCalls;
        return firmwareAlive;
    }

    bool reloadFirmware()
    {
        ++reloadCalls;
        if (!reloadOk) return false;
        firmwareAlive = true;
        return true;
    }

    bool irqLatched() const { return pendingEdges > 0; }

    void maskAndClearIrq()
    {
        irqArmed = false;
        if (pendingEdges > 0) --pendingEdges;
        ++maskClearCalls;
    }

    void armIrq()
    {
        irqArmed = true;
        ++armCalls;
        if (raceEdgeAfterDrain) {
            raceEdgeAfterDrain = false;
            ++pendingEdges;
        }
    }

    bool readFrame()
    {
        ++frameReads;
        if (nextFrameRecovery) {
            nextFrameRecovery = false;
            firmwareAlive = false;
            return false;
        }
        return true;
    }
};

}  // namespace

int main()
{
    using namespace sm8750touch;

    {
        DisplayDoubleTap d;
        d.begin(0);
        auto press = [&](uint64_t t, int x = 500) {
            assert(!d.frame(t, 1, 1, x, 500));
        };
        auto click = [&](uint64_t t, int x = 500) {
            press(t, x);
            return d.frame(t + 50, 0);
        };
        assert(!click(100)); // blanking guard
        assert(!click(400) && click(550));
        assert(!click(800) && !click(1300)); // too slow
        assert(!click(1460, 950)); // too far
        press(1660, 950);
        assert(!d.frame(1900, 0)); // long press
        press(2000);
        press(2030, 800);
        assert(!d.frame(2050, 0) && !click(2200)); // swipe
        assert(!d.frame(2350, 2) && !d.frame(2400, 0));
        assert(!click(2500)); // multitouch broke the sequence
        d.reject(); // invalid checksum
        assert(!d.frame(2560, 0) && !click(2660));
        d.clear(); // cover closed or system suspended
        assert(!click(2800) && !click(2860)); // bounce
        assert(!click(3100) && click(3270));
        assert(!d.pending && !d.finger && !d.x && !d.y);
    }

    // 1. Display sleep -> wake after panel reset (SRAM lost) + latched falling edges:
    //    pauses cleanly on sleep, reloads cascade firmware on wake, drains latched edges,
    //    arms IRQ in Active, and returns bounded kActiveIdleWaitMs when idle.
    {
        FakeTouchHw hw;
        TouchWakeMachine m;

        // Sleep: masks IRQ, returns bounded 60 s idle wait, zero SPI reads while asleep.
        assert(m.step(hw, true, true) == kAsleepWaitMs);
        assert(m.phase == WakePhase::Asleep && m.sleeps == 1 && !hw.irqArmed);
        assert(m.step(hw, true, true) == kAsleepWaitMs);
        assert(m.sleeps == 1 && hw.sleepCalls == 2 && hw.checkCalls == 0 && hw.frameReads == 0);

        // Panel resets TDDI SRAM across sleep, 1 stale edge cleared on Wake, then 3 edges arrive.
        hw.firmwareAlive = false;
        hw.pendingEdges = 4;  // Wake maskAndClearIrq consumes 1, leaving 3 real edges
        hw.raceEdgeAfterDrain = true;

        const uint32_t waitMs = m.step(hw, false, true);
        assert(waitMs == kActiveIdleWaitMs);
        assert(m.phase == WakePhase::Active);
        assert(m.wakes == 1 && m.aliveChecks == 0 && m.aliveSkips == 0 && m.reloads == 1);
        assert(m.drainedFrames == 3 && hw.frameReads == 3 && hw.irqArmed);
        // The edge arriving at armIrq() stays latched for the next pass and interrupts immediately.
        assert(hw.irqLatched());
        assert(m.step(hw, false, true) == kActiveIdleWaitMs);
        assert(hw.frameReads == 4 && !hw.irqLatched() && hw.irqArmed);
    }

    // 2. Display sleep -> wake even when passive SRAM still holds stale 0xa0 (L12B stays powered across
    //    DCS 0x10/0x11): unconditionally reloads cascade firmware (500 ms TDDI settle) rather than trusting
    //    T=0 ms SRAM, then drains latched edges and re-arms cleanly.
    {
        FakeTouchHw hw;
        TouchWakeMachine m;
        assert(m.step(hw, true, true) == kAsleepWaitMs);
        hw.firmwareAlive = true;
        hw.pendingEdges = 3;  // 1 cleared on Wake + 2 frames in Active

        assert(m.step(hw, false, true) == kActiveIdleWaitMs);
        assert(m.phase == WakePhase::Active);
        assert(m.wakes == 1 && m.aliveChecks == 0 && m.aliveSkips == 0 && m.reloads == 1);
        assert(m.drainedFrames == 2 && hw.frameReads == 2 && hw.irqArmed);

        // Non-sleep FwCheckOrReload probe (forceReload == false) uses checkFirmwareAlive().
        m.phase = WakePhase::FwCheckOrReload;
        assert(m.step(hw, false, true) == kActiveIdleWaitMs);
        assert(m.aliveChecks == 1 && m.aliveSkips == 1 && m.reloads == 1);
    }

    // 3. Reload failure retries after 1500 ms (NVT_TOUCH_ESD_CHECK_PERIOD) without dropping to Active;
    //    succeeds on retry.
    {
        FakeTouchHw hw;
        TouchWakeMachine m;
        m.step(hw, true, true);
        hw.firmwareAlive = false;
        hw.reloadOk = false;

        assert(m.step(hw, false, true) == kAwakeCheckMs);
        assert(m.phase == WakePhase::FwCheckOrReload && m.reloadFailures == 1 && m.forceReload);
        assert(!hw.irqArmed);

        hw.reloadOk = true;
        assert(m.step(hw, false, true) == kActiveIdleWaitMs);
        assert(m.phase == WakePhase::Active && m.reloads == 1 && !m.forceReload && hw.irqArmed);
    }

    // 4. Six-0x77 ESD recovery frame in Active transitions to FwCheckOrReload and reloads firmware.
    {
        FakeTouchHw hw;
        TouchWakeMachine m;
        hw.pendingEdges = 1;
        hw.nextFrameRecovery = true;

        assert(m.step(hw, false, true) == kDrainYieldMs);
        assert(m.phase == WakePhase::FwCheckOrReload && m.forceReload);

        assert(m.step(hw, false, true) == kActiveIdleWaitMs);
        assert(m.phase == WakePhase::Active && m.reloads == 1 && !m.forceReload && hw.irqArmed);
    }

    // 5. Continuous latched burst (> kMaxDrainFrames) is bounded per pass and finishes next pass.
    {
        FakeTouchHw hw;
        TouchWakeMachine m;
        hw.pendingEdges = kMaxDrainFrames + 3;

        assert(m.step(hw, false, true) == kDrainYieldMs);
        assert(m.phase == WakePhase::Active && hw.frameReads == kMaxDrainFrames && !hw.irqArmed);

        assert(m.step(hw, false, true) == kActiveIdleWaitMs);
        assert(m.phase == WakePhase::Active && hw.frameReads == kMaxDrainFrames + 3 && hw.irqArmed);
    }

    // 6. Regression for Issues #119/#122: GPIO162 rests physically LOW between falling-edge pulses
    //    (gpioRestingLow == true, pendingEdges == 0). Untouched boot & wake must immediately stay in
    //    Active with IRQ armed, perform ZERO SPI reads, and wait 60 s bounded when IRQ is live.
    {
        FakeTouchHw hw;
        hw.gpioRestingLow = true;
        hw.pendingEdges = 0;
        TouchWakeMachine m;

        assert(m.step(hw, false, true) == kActiveIdleWaitMs);
        assert(m.phase == WakePhase::Active && hw.irqArmed && hw.frameReads == 0);
        // IRQ-down fallback interval remains distinct from live Active.
        assert(m.step(hw, false, false) == kFallbackPollMs && hw.frameReads == 0);
    }

    // Phase 1 display-off double-tap wake tests (toggle, lid close, system sleep, checksum reject,
    // non-double-tap ID, deduplication, no fake wake success, arm failure fallback, and recovery).
    struct FakeGestureHw : FakeTouchHw {
        bool armOk = true;
        uint8_t armAck = 0x00;
        bool wakeOk = true;
        GestureReadResult nextGesture = GestureReadResult::DoubleTap;
        uint8_t nextGestureId = 30;
        uint8_t nextGestureCode = 15;
        unsigned prepareCalls = 0;
        unsigned armGestureCalls = 0;
        unsigned disarmGestureCalls = 0;
        unsigned gestureReads = 0;
        unsigned wakeCalls = 0;
        unsigned sleepAcks = 0;

        void onSleep()
        {
            FakeTouchHw::onSleep();
            ++sleepAcks;
        }
        void prepareGesture() { ++prepareCalls; }
        bool armGestureMode(uint8_t &ack)
        {
            ++armGestureCalls;
            ack = armOk ? armAck : 0xff;
            return armOk;
        }
        void disarmGesture()
        {
            irqArmed = false;
            ++disarmGestureCalls;
        }
        GestureReadResult readGesture(uint8_t &id, uint8_t &code)
        {
            ++gestureReads;
            id = nextGestureId;
            code = nextGestureCode;
            return nextGesture;
        }
        bool requestScreenWake()
        {
            ++wakeCalls;
            return wakeOk;
        }
    };

    // 7. Default OFF: display off stays Asleep without arming; runtime toggle ON arms GestureArmed
    //    with zero polling (kAsleepWaitMs); runtime toggle OFF immediately disarms back to Asleep.
    {
        FakeGestureHw hw;
        TouchWakeMachine m;
        WakeRequest req{};
        req.displayDark = true;
        req.lidOpen = true;
        req.irqLive = true;
        req.doubleTapEnabled = false;

        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::Asleep && hw.armGestureCalls == 0 && !hw.irqArmed);

        // Runtime toggle ON while display is off.
        req.doubleTapEnabled = true;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::GestureArmed && hw.armGestureCalls == 1 && hw.prepareCalls == 1);
        assert(hw.irqArmed && m.doubleTap.armSuccesses == 1 && m.doubleTap.lastArmAck == 0x00);

        // Idle pass while armed: zero SPI gesture reads, bounded 60 s wait (no polling).
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(hw.gestureReads == 0 && hw.irqArmed);

        // Runtime toggle OFF while display is off: immediately disarms and returns to Asleep.
        req.doubleTapEnabled = false;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::Asleep && hw.disarmGestureCalls == 1 && !hw.irqArmed);
        assert(m.doubleTap.disarms == 1);
    }

    // 8. Lid closed/unknown and IRQ-unavailable gating: never arms when lid is closed or IRQ is down;
    //    closing the lid while GestureArmed immediately disarms.
    {
        FakeGestureHw hw;
        TouchWakeMachine m;
        WakeRequest req{};
        req.displayDark = true;
        req.doubleTapEnabled = true;
        req.lidOpen = false;
        req.irqLive = true;

        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::Asleep && hw.armGestureCalls == 0);

        // IRQ unavailable also blocks arming even when lid is open.
        req.lidOpen = true;
        req.irqLive = false;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::Asleep && hw.armGestureCalls == 0);

        // Open lid + live IRQ arms, then lid close disarms immediately.
        req.irqLive = true;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::GestureArmed && hw.irqArmed);

        req.lidOpen = false;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::Asleep && hw.disarmGestureCalls == 1 && !hw.irqArmed);
    }

    // 9. System sleep while GestureArmed: immediately disarms, transitions to Asleep, acks pending sleep,
    //    and on resume reloads cascade firmware cleanly back to Active.
    {
        FakeGestureHw hw;
        TouchWakeMachine m;
        WakeRequest req{};
        req.displayDark = true;
        req.doubleTapEnabled = true;
        req.lidOpen = true;
        req.irqLive = true;

        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::GestureArmed);

        req.systemAsleep = true;
        const unsigned acksBefore = hw.sleepAcks;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::Asleep && hw.disarmGestureCalls == 1 && !hw.irqArmed);
        assert(hw.sleepAcks == acksBefore + 1);

        // System + display wake: full cascade reload back to Active.
        req.systemAsleep = false;
        req.displayDark = false;
        assert(m.stepWithGesture(hw, req) == kActiveIdleWaitMs);
        assert(m.phase == WakePhase::Active && m.reloads == 1 && hw.irqArmed);
    }

    // 10. Checksum rejection, non-double-tap ID ignore, wake failure honesty, and deduplication.
    {
        FakeGestureHw hw;
        TouchWakeMachine m;
        WakeRequest req{};
        req.displayDark = true;
        req.doubleTapEnabled = true;
        req.lidOpen = true;
        req.irqLive = true;

        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::GestureArmed);

        // Bad checksum rejected without waking.
        hw.pendingEdges = 1;
        hw.nextGesture = GestureReadResult::BadChecksum;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.doubleTap.gestureIrqs == 1 && m.doubleTap.checksumRejects == 1 && hw.wakeCalls == 0);

        // Non-double-tap gesture ID ignored without waking.
        hw.pendingEdges = 1;
        hw.nextGesture = GestureReadResult::OtherId;
        hw.nextGestureId = 30;
        hw.nextGestureCode = 14;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.doubleTap.nonDoubleTapIds == 1 && m.doubleTap.lastGestureCode == 14 && hw.wakeCalls == 0);

        // Double-tap when system wake call fails: never fakes success or locks out retry.
        hw.pendingEdges = 1;
        hw.nextGesture = GestureReadResult::DoubleTap;
        hw.nextGestureId = 30;
        hw.nextGestureCode = 15;
        hw.wakeOk = false;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.doubleTap.wakeRequests == 1 && m.doubleTap.wakeFailures == 1 && m.doubleTap.wakeSuccesses == 0);

        // Double-tap succeeds, then a second double-tap in the same display-off cycle is deduplicated.
        hw.wakeOk = true;
        hw.pendingEdges = 2;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.doubleTap.wakeRequests == 2 && m.doubleTap.wakeSuccesses == 1 && m.doubleTap.wakeDeduped == 1);
        assert(hw.wakeCalls == 2);

        // Display turns on: disarms gesture mode, reloads cascade firmware, and resets dedup for next cycle.
        req.displayDark = false;
        assert(m.stepWithGesture(hw, req) == kActiveIdleWaitMs);
        assert(m.phase == WakePhase::Active && m.reloads == 1 && !m.gestureWakeSent);
    }

    // 11. Arm failure safe fallback and ESD recovery frame while GestureArmed.
    {
        FakeGestureHw hw;
        TouchWakeMachine m;
        WakeRequest req{};
        req.displayDark = true;
        req.doubleTapEnabled = true;
        req.lidOpen = true;
        req.irqLive = true;
        hw.armOk = false;

        // Arm fails: safely falls back to Asleep without retry loop.
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::Asleep && m.doubleTap.armFailures == 1 && !hw.irqArmed);
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(hw.armGestureCalls == 1);

        // Toggling off then on clears failure latch and allows a fresh arm.
        req.doubleTapEnabled = false;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        hw.armOk = true;
        req.doubleTapEnabled = true;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::GestureArmed && m.doubleTap.armSuccesses == 1);

        // ESD/watchdog recovery report while armed: disarms cleanly to Asleep, then display-on reloads firmware.
        hw.pendingEdges = 1;
        hw.nextGesture = GestureReadResult::Recovery;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::Asleep && m.doubleTap.recoveryReports == 1 && m.forceReload);

        req.displayDark = false;
        assert(m.stepWithGesture(hw, req) == kActiveIdleWaitMs);
        assert(m.phase == WakePhase::Active && m.reloads == 1 && !m.forceReload);
    }

    return 0;
}
