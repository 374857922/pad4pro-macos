// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for the NT36536 display sleep/wake, cascade firmware reload,
// and edge-latched GPIO162 state machine (including regression coverage for
// resting-low GPIO162 with bias-disable per sm8750-erhai.dts).
#include "TouchWake.h"
#include "TouchSleepTrace.h"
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

    // Stage-1 deep-sleep trace tests (TouchSleepTrace + TouchWakeMachine integration):
    // covers display-off only, normal s2idle (HW & SW gesture armed), WillNotSleep cancel
    // (both after ack and before worker runs), consecutive multi-cycles without stale carryover,
    // reload retry & non-sleep ESD isolation, and stray end-event immunity.
    struct SleepTraceRig {
        FakeGestureHw hw{};
        TouchWakeMachine wake{};
        TouchSleepTrace trace{};
        uint64_t clockMs = 1000;
        uint32_t requestedMode = 0;  // 0=off, 1=hw, 2=sw
        bool softwareArmed = false;
        bool armSampledThisDark = false;
        bool raceWillSleepInStep = false;
        uint32_t armReset = 0xa0;
        uint32_t armFirmware = 1;
        uint32_t gpioLevel = 0;
        bool pendingSleepRef = false;
        uint32_t staleAcks = 0;
        uint64_t edges = 0;

        void fireWillSleep()
        {
            trace.recordWillSleep(clockMs);
            if (pendingSleepRef) ++staleAcks;
            pendingSleepRef = true;
        }
        void fireWillNotSleep()
        {
            if (pendingSleepRef) {
                pendingSleepRef = false;
                ++staleAcks;
            }
            trace.recordWillNotSleep(clockMs);
        }
        void fireHasPoweredOn()
        {
            if (pendingSleepRef) {
                pendingSleepRef = false;
                ++staleAcks;
            }
            trace.recordHasPoweredOn(clockMs);
        }

        uint32_t stepWorker(bool displayDark, bool systemAsleep, bool lidOpen, bool irqLive = true)
        {
            WakeRequest req{};
            req.displayDark = displayDark;
            req.systemAsleep = systemAsleep;
            req.doubleTapEnabled = requestedMode != 0;
            req.lidOpen = lidOpen;
            req.irqLive = irqLive;

            const bool wasArmed = wake.gestureArmed();
            trace.consumeInbox();
            if (raceWillSleepInStep) {
                raceWillSleepInStep = false;
                fireWillSleep();
            }
            if (!req.displayDark && !req.systemAsleep) armSampledThisDark = false;

            if (trace.needsPreSnapshot() && req.systemAsleep) {
                PreSleepSnapshot snap{};
                if (wasArmed) {
                    snap.armed = softwareArmed ? PreArmedKind::SoftwareDoubleTap : PreArmedKind::HardwareGesture;
                }
                snap.mode = requestedMode;
                snap.lidOpen = req.lidOpen ? 1u : 0u;
                snap.irqEnabled = hw.irqArmed ? 1u : 0u;
                snap.irqLatched = hw.irqLatched() ? 1u : 0u;
                snap.gpioLevel = gpioLevel;
                snap.irqCount = edges + wake.doubleTap.gestureIrqs;
                if (armSampledThisDark) {
                    snap.fwAlive = armFirmware ? PreFwAliveKind::Alive : PreFwAliveKind::Dead;
                    snap.resetState = armReset;
                    snap.gestureAck = softwareArmed ? 0xffu : uint32_t(wake.doubleTap.lastArmAck);
                }
                trace.recordPreSnapshot(snap);
                armSampledThisDark = false;
            }
            if (trace.needsPostSnapshot() && !req.systemAsleep) {
                PostWakeSnapshot snap{};
                snap.lidOpen = req.lidOpen ? 1u : 0u;
                snap.irqEnabled = hw.irqArmed ? 1u : 0u;
                snap.irqLatched = hw.irqLatched() ? 1u : 0u;
                snap.gpioLevel = gpioLevel;
                snap.irqCount = edges + wake.doubleTap.gestureIrqs;
                trace.recordPostSnapshot(snap);
            }

            struct Ops {
                SleepTraceRig *rig;
                bool inSystemSleep;
                bool disarmedForSleep;
                void onSleep()
                {
                    rig->hw.onSleep();
                    if (inSystemSleep) {
                        const bool acked = rig->pendingSleepRef;
                        rig->pendingSleepRef = false;
                        if (acked) rig->trace.onAck(rig->clockMs, disarmedForSleep);
                    }
                }
                void prepareGesture() { rig->hw.prepareGesture(); }
                bool armGestureMode(uint8_t &ack)
                {
                    rig->softwareArmed = rig->requestedMode == 2;
                    rig->armSampledThisDark = true;
                    return rig->hw.armGestureMode(ack);
                }
                void disarmGesture()
                {
                    if (inSystemSleep) disarmedForSleep = true;
                    rig->hw.disarmGesture();
                }
                GestureReadResult readGesture(uint8_t &id, uint8_t &code) { return rig->hw.readGesture(id, code); }
                bool requestScreenWake() { return rig->hw.requestScreenWake(); }
                void syncPen() { rig->hw.syncPen(); }
                bool checkFirmwareAlive()
                {
                    const bool alive = rig->hw.checkFirmwareAlive();
                    if (alive) rig->trace.onReloadSkippedAlive(rig->clockMs);
                    return alive;
                }
                bool reloadFirmware()
                {
                    const bool ok = rig->hw.reloadFirmware();
                    rig->trace.onReloadResult(ok, rig->clockMs);
                    return ok;
                }
                bool irqLatched() { return rig->hw.irqLatched(); }
                void maskAndClearIrq() { rig->hw.maskAndClearIrq(); }
                void armIrq() { rig->hw.armIrq(); }
                bool readFrame()
                {
                    ++rig->edges;
                    return rig->hw.readFrame();
                }
            } ops{this, req.systemAsleep, false};

            const uint32_t waitMs = wake.stepWithGesture(ops, req);
            trace.onDisplayState(req.displayDark, req.systemAsleep);
            return waitMs;
        }
    };

    // 12. Display-off only (no system s2idle): distinguishes screen-off from system sleep;
    //     display-on reload is never misattributed to a sleep cycle.
    {
        SleepTraceRig rig;
        rig.requestedMode = 1;
        assert(rig.trace.phase == SleepPhase::Awake && rig.trace.cycle == 0);
        assert(rig.trace.needsPublish());
        rig.trace.markPublished();

        // Display goes dark without WillSleep -> arms HW gesture, increments displayOffCount only.
        assert(rig.stepWorker(true, false, true) == kAsleepWaitMs);
        assert(rig.wake.gestureArmed());
        assert(rig.trace.phase == SleepPhase::DisplayOffOnly);
        assert(rig.trace.displayOffCount == 1);
        assert(rig.trace.cycle == 0 && rig.trace.outcome == SleepOutcome::None);
        assert(rig.trace.ackCount == 0 && rig.trace.poweredOnCount == 0 && rig.trace.willNotSleepCount == 0);
        assert(rig.trace.needsPublish());
        rig.trace.markPublished();

        // Idle dark pass causes no spurious publish or extra displayOffCount.
        assert(rig.stepWorker(true, false, true) == kAsleepWaitMs);
        assert(rig.trace.displayOffCount == 1 && !rig.trace.needsPublish());

        // Display turns back on: reloads firmware, returns Awake, cycle stays 0, reloadResult stays NotStarted.
        assert(rig.stepWorker(false, false, true) == kActiveIdleWaitMs);
        assert(rig.wake.phase == WakePhase::Active && rig.wake.reloads == 1);
        assert(rig.trace.phase == SleepPhase::Awake && rig.trace.cycle == 0);
        assert(rig.trace.reloadResult == ReloadOutcome::NotStarted && rig.trace.reloadAttempts == 0);
    }

    // 13. Normal s2idle cycle (HW gesture armed -> WillSleep -> disarm & ack -> HasPoweredOn
    //     while display dark with latched edge -> display on -> reload fail then retry ok ->
    //     subsequent ESD recovery does not overwrite sleep reload stats).
    {
        SleepTraceRig rig;
        rig.requestedMode = 1;
        rig.edges = 40;
        rig.armReset = 0xa0;
        rig.armFirmware = 1;
        rig.hw.armAck = 0x00;

        // Display turns off and arms hardware gesture mode.
        assert(rig.stepWorker(true, false, true) == kAsleepWaitMs);
        assert(rig.wake.gestureArmed() && rig.trace.phase == SleepPhase::DisplayOffOnly);
        rig.hw.pendingEdges = 2;
        rig.hw.nextGesture = GestureReadResult::NoWake;
        assert(rig.stepWorker(true, false, true) == kAsleepWaitMs);
        assert(rig.wake.doubleTap.gestureIrqs == 2);

        // SystemWillSleep arrives at t=5000 ms; worker parks & acks at t=5012 ms.
        rig.clockMs = 5000;
        rig.fireWillSleep();
        rig.clockMs = 5012;
        rig.gpioLevel = 0;
        assert(rig.stepWorker(true, true, true) == kAsleepWaitMs);
        assert(rig.wake.phase == WakePhase::Asleep && !rig.hw.irqArmed);
        assert(rig.trace.cycle == 1 && rig.trace.outcome == SleepOutcome::Acked);
        assert(rig.trace.phase == SleepPhase::SystemSleepAcked);
        assert(rig.trace.willSleepMs == 5000 && rig.trace.ackDelayMs == 12 && rig.trace.ackCount == 1);
        assert(rig.trace.pre.armed == PreArmedKind::HardwareGesture && rig.trace.pre.mode == 1);
        assert(rig.trace.preDisarmed == 1 && rig.trace.pre.lidOpen == 1);
        assert(rig.trace.pre.irqEnabled == 1 && rig.trace.pre.irqLatched == 0 && rig.trace.pre.gpioLevel == 0);
        assert(rig.trace.pre.irqCount == 42);
        assert(rig.trace.pre.fwAlive == PreFwAliveKind::Alive && rig.trace.pre.resetState == 0xa0);
        assert(rig.trace.pre.gestureAck == 0x00);
        rig.trace.markPublished();

        // Second idle pass while still in s2idle: no re-sampling, no double ack, no re-publish.
        rig.clockMs = 65000;
        assert(rig.stepWorker(true, true, true) == kAsleepWaitMs);
        assert(rig.trace.ackCount == 1 && !rig.trace.needsPreSnapshot() && !rig.trace.needsPublish());

        // HasPoweredOn at t=70000 ms while display is still dark,
        // with a latched edge and gpioLevel=1 visible post-wake.
        rig.clockMs = 70000;
        rig.hw.pendingEdges = 1;
        rig.gpioLevel = 1;
        rig.fireHasPoweredOn();
        // Display still dark -> stays Resuming, captures post-wake snapshot, no reload yet.
        assert(rig.stepWorker(true, false, true) == kAsleepWaitMs);
        assert(rig.trace.outcome == SleepOutcome::HasPoweredOn && rig.trace.poweredOnCount == 1);
        assert(rig.trace.durationMs == 65000 && rig.trace.phase == SleepPhase::Resuming);
        assert(rig.trace.post.lidOpen == 1 && rig.trace.post.irqEnabled == 0);
        assert(rig.trace.post.irqLatched == 1 && rig.trace.post.gpioLevel == 1 && rig.trace.post.irqCount == 42);
        assert(rig.trace.reloadResult == ReloadOutcome::NotStarted && rig.trace.reloadAttempts == 0);

        // Display turns on: first reload fails, retry succeeds.
        rig.hw.reloadOk = false;
        rig.clockMs = 70200;
        assert(rig.stepWorker(false, false, true) == kAwakeCheckMs);
        assert(rig.trace.reloadResult == ReloadOutcome::Failed && rig.trace.reloadAttempts == 1);
        assert(rig.trace.phase == SleepPhase::Resuming && rig.trace.reloadMs == 0);

        rig.hw.reloadOk = true;
        rig.clockMs = 71750;
        assert(rig.stepWorker(false, false, true) == kActiveIdleWaitMs);
        assert(rig.trace.reloadResult == ReloadOutcome::Succeeded && rig.trace.reloadAttempts == 2);
        assert(rig.trace.reloadMs == 1750 && rig.trace.phase == SleepPhase::Awake);

        // Later non-sleep ESD recovery reload must NOT overwrite the sleep cycle's reload stats.
        rig.hw.pendingEdges = 1;
        rig.hw.nextFrameRecovery = true;
        assert(rig.stepWorker(false, false, true) == kDrainYieldMs);
        rig.clockMs = 90000;
        assert(rig.stepWorker(false, false, true) == kActiveIdleWaitMs);
        assert(rig.trace.reloadResult == ReloadOutcome::Succeeded && rig.trace.reloadAttempts == 2);
        assert(rig.trace.reloadMs == 1750);
    }

    // 14. Cancelled sleep (WillNotSleep): both after worker ack and before worker runs.
    {
        // 14a. WillSleep -> worker disarms SW double-tap & acks -> WillNotSleep -> display on reloads.
        SleepTraceRig rig;
        rig.requestedMode = 2;  // software double-tap
        assert(rig.stepWorker(true, false, true) == kAsleepWaitMs);
        assert(rig.wake.gestureArmed());

        rig.clockMs = 2000;
        rig.fireWillSleep();
        rig.clockMs = 2005;
        assert(rig.stepWorker(true, true, true) == kAsleepWaitMs);
        assert(rig.trace.pre.armed == PreArmedKind::SoftwareDoubleTap && rig.trace.pre.mode == 2);
        assert(rig.trace.pre.gestureAck == 0xffu && rig.trace.preDisarmed == 1);
        assert(rig.trace.ackDelayMs == 5 && rig.trace.ackCount == 1);

        rig.clockMs = 2040;
        rig.fireWillNotSleep();
        rig.clockMs = 2090;
        assert(rig.stepWorker(false, false, true) == kActiveIdleWaitMs);
        assert(rig.trace.outcome == SleepOutcome::WillNotSleep && rig.trace.willNotSleepCount == 1);
        assert(rig.trace.durationMs == 40 && rig.trace.reloadResult == ReloadOutcome::Succeeded);
        assert(rig.trace.reloadMs == 50 && rig.trace.phase == SleepPhase::Awake);

        // 14b. WillSleep -> WillNotSleep BEFORE worker runs: no ack counted, no reload required,
        //      preValid stays false while postValid becomes true.
        SleepTraceRig fast;
        fast.clockMs = 3000;
        fast.fireWillSleep();
        fast.clockMs = 3015;
        fast.fireWillNotSleep();
        assert(!fast.pendingSleepRef && fast.staleAcks == 1);
        assert(fast.stepWorker(false, false, true) == kActiveIdleWaitMs);
        assert(fast.trace.cycle == 1 && fast.trace.outcome == SleepOutcome::WillNotSleep);
        assert(!fast.trace.preValid && fast.trace.postValid);
        assert(fast.trace.willNotSleepCount == 1 && fast.trace.ackCount == 0 && fast.trace.ackDelayMs == 0);
        assert(fast.trace.durationMs == 15 && fast.trace.reloadResult == ReloadOutcome::NotStarted);
        assert(fast.trace.phase == SleepPhase::Awake);
    }

    // 15. Consecutive multi-cycles and zero stale carryover + stray end-event immunity.
    {
        SleepTraceRig rig;
        // Stray HasPoweredOn before any WillSleep is ignored for per-cycle outcome/duration.
        rig.clockMs = 500;
        rig.fireHasPoweredOn();
        assert(rig.stepWorker(false, false, true) == kActiveIdleWaitMs);
        assert(rig.trace.cycle == 0 && rig.trace.outcome == SleepOutcome::None && rig.trace.durationMs == 0);
        assert(!rig.trace.preValid && !rig.trace.postValid);

        // Cycle 1: HW armed, lid open, HasPoweredOn, reload succeeded.
        rig.requestedMode = 1;
        rig.armReset = 0xa1;
        rig.armFirmware = 1;
        rig.hw.armAck = 0x00;
        assert(rig.stepWorker(true, false, true) == kAsleepWaitMs);
        rig.clockMs = 10000;
        rig.fireWillSleep();
        rig.clockMs = 10010;
        assert(rig.stepWorker(true, true, true) == kAsleepWaitMs);
        assert(rig.trace.preValid && !rig.trace.postValid);
        rig.clockMs = 20000;
        rig.fireHasPoweredOn();
        rig.clockMs = 20600;
        assert(rig.stepWorker(false, false, true) == kActiveIdleWaitMs);
        assert(rig.trace.cycle == 1 && rig.trace.reloadResult == ReloadOutcome::Succeeded);
        assert(rig.trace.preValid && rig.trace.postValid);
        assert(rig.trace.pre.resetState == 0xa1 && rig.trace.pre.gestureAck == 0x00 && rig.trace.pre.lidOpen == 1);

        // Cycle 2: Display off with double-tap OFF and lid closed (no arming, no SPI probed).
        // Verify ZERO stale carryover from Cycle 1!
        rig.requestedMode = 0;
        assert(rig.stepWorker(true, false, false) == kAsleepWaitMs);
        rig.clockMs = 30000;
        rig.fireWillSleep();
        rig.clockMs = 30003;
        assert(rig.stepWorker(true, true, false) == kAsleepWaitMs);
        assert(rig.trace.cycle == 2 && rig.trace.outcome == SleepOutcome::Acked);
        assert(rig.trace.preValid && !rig.trace.postValid);
        assert(rig.trace.ackCount == 2 && rig.trace.ackDelayMs == 3 && rig.trace.durationMs == 0);
        assert(rig.trace.pre.armed == PreArmedKind::None && rig.trace.pre.mode == 0 && rig.trace.preDisarmed == 0);
        assert(rig.trace.pre.lidOpen == 0);
        assert(rig.trace.pre.fwAlive == PreFwAliveKind::NotSampled);
        assert(rig.trace.pre.resetState == 0 && rig.trace.pre.gestureAck == 0xffu);
        assert(rig.trace.post.lidOpen == 0 && rig.trace.post.irqLatched == 0 && rig.trace.post.irqCount == 0);
        assert(rig.trace.reloadResult == ReloadOutcome::NotStarted && rig.trace.reloadAttempts == 0 && rig.trace.reloadMs == 0);

        rig.clockMs = 35000;
        rig.fireWillNotSleep();
        rig.clockMs = 35100;
        assert(rig.stepWorker(false, false, true) == kActiveIdleWaitMs);
        assert(rig.trace.cycle == 2 && rig.trace.outcome == SleepOutcome::WillNotSleep);
        assert(rig.trace.preValid && rig.trace.postValid);
        assert(rig.trace.willNotSleepCount == 1 && rig.trace.durationMs == 5000);
        assert(rig.trace.post.lidOpen == 1 && rig.trace.reloadResult == ReloadOutcome::Succeeded);
        assert(rig.trace.reloadAttempts == 1 && rig.trace.reloadMs == 100);
    }

    // 16. Regression: WillSleep racing into a display-off-only pass (inSystemSleep == false)
    //     must NOT prematurely swallow pendingSleepRef before consumeInbox() + pre-snapshot run.
    {
        SleepTraceRig rig;
        rig.requestedMode = 0;
        rig.clockMs = 40000;
        rig.raceWillSleepInStep = true;
        // Display-off pass runs onSleep() with inSystemSleep == false while WillSleep arrived mid-step.
        assert(rig.stepWorker(true, false, true) == kAsleepWaitMs);
        assert(rig.pendingSleepRef);
        assert(rig.trace.cycle == 0 && rig.trace.ackCount == 0 && !rig.trace.preValid);

        // Next kicked worker pass runs with inSystemSleep == true: captures pre-snapshot and acks cleanly.
        rig.clockMs = 40004;
        assert(rig.stepWorker(true, true, true) == kAsleepWaitMs);
        assert(!rig.pendingSleepRef);
        assert(rig.trace.cycle == 1 && rig.trace.outcome == SleepOutcome::Acked);
        assert(rig.trace.phase == SleepPhase::SystemSleepAcked);
        assert(rig.trace.preValid && !rig.trace.postValid);
        assert(rig.trace.ackCount == 1 && rig.trace.ackDelayMs == 4);
    }

    // 17. Duplicate/stray HasPoweredOn or WillNotSleep for an already-ended cycle (e.g. dark-wake
    //     to full-wake) must preserve outcome/duration/reload and never wedge phase in Resuming.
    {
        SleepTraceRig rig;
        rig.clockMs = 50000;
        rig.fireWillSleep();
        rig.clockMs = 50005;
        assert(rig.stepWorker(true, true, true) == kAsleepWaitMs);
        rig.clockMs = 60000;
        rig.fireHasPoweredOn();
        rig.clockMs = 60120;
        assert(rig.stepWorker(false, false, true) == kActiveIdleWaitMs);
        assert(rig.trace.cycle == 1 && rig.trace.outcome == SleepOutcome::HasPoweredOn);
        assert(rig.trace.durationMs == 10000 && rig.trace.reloadResult == ReloadOutcome::Succeeded);
        assert(rig.trace.reloadMs == 120 && rig.trace.phase == SleepPhase::Awake);

        // Duplicate HasPoweredOn after cycle 1 already ended and reloaded.
        rig.clockMs = 90000;
        rig.fireHasPoweredOn();
        assert(rig.stepWorker(false, false, true) == kActiveIdleWaitMs);
        assert(rig.trace.poweredOnCount == 2);
        assert(rig.trace.outcome == SleepOutcome::HasPoweredOn && rig.trace.durationMs == 10000);
        assert(rig.trace.reloadResult == ReloadOutcome::Succeeded && rig.trace.reloadMs == 120);
        assert(rig.trace.phase == SleepPhase::Awake && !rig.trace.awaitingReload());

        // Cycle 2: back-to-back WillNotSleep + stray HasPoweredOn before worker consumes inbox.
        rig.clockMs = 100000;
        rig.fireWillSleep();
        rig.clockMs = 100020;
        rig.fireWillNotSleep();
        rig.clockMs = 105000;
        rig.fireHasPoweredOn();
        assert(!rig.pendingSleepRef && rig.staleAcks == 1);
        assert(rig.stepWorker(false, false, true) == kActiveIdleWaitMs);
        assert(rig.trace.cycle == 2 && rig.trace.outcome == SleepOutcome::WillNotSleep);
        assert(rig.trace.durationMs == 20 && rig.trace.willNotSleepCount == 1 && rig.trace.poweredOnCount == 3);
        assert(rig.trace.reloadResult == ReloadOutcome::NotStarted && rig.trace.phase == SleepPhase::Awake);
    }

    // 18. Dark-wake after s2idle panel reset (forceReload=true, gestureArmFailed=false, displayDark=true):
    //     reloads firmware once when double-tap enabled & lid open, then arms gesture mode if still dark
    //     or transitions cleanly to Active without double-reloading if display woke mid-download.
    {
        FakeGestureHw hw;
        TouchWakeMachine m;
        WakeRequest req{};
        req.displayDark = true;
        req.systemAsleep = false;
        req.doubleTapEnabled = true;
        req.lidOpen = true;
        req.irqLive = true;

        // Simulate post-s2idle dark wake where DPU reset panel SRAM.
        m.phase = WakePhase::Asleep;
        m.forceReload = true;
        hw.firmwareAlive = false;

        // First pass reloads firmware and yields briefly to re-check fresh display state.
        assert(m.stepWithGesture(hw, req) == kDrainYieldMs);
        assert(m.reloads == 1 && !m.forceReload && m.phase == WakePhase::FwCheckOrReload && hw.firmwareAlive);

        // Display still dark -> immediately arms gesture mode without reloading again.
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::GestureArmed && m.reloads == 1 && hw.armGestureCalls == 1 && hw.irqArmed);

        // If display turns on right after dark-wake reload (before arming), skips second download via alive check.
        m.phase = WakePhase::Asleep;
        m.forceReload = true;
        hw.firmwareAlive = false;
        assert(m.stepWithGesture(hw, req) == kDrainYieldMs);
        assert(m.reloads == 2 && !m.forceReload && m.phase == WakePhase::FwCheckOrReload);
        req.displayDark = false;
        assert(m.stepWithGesture(hw, req) == kActiveIdleWaitMs);
        assert(m.phase == WakePhase::Active && m.reloads == 2 && m.aliveSkips == 1 && hw.irqArmed);

        // When double-tap is OFF or lid is CLOSED on dark wake, never wastes power reloading while dark.
        m.phase = WakePhase::Asleep;
        m.forceReload = true;
        req.displayDark = true;
        req.doubleTapEnabled = false;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.reloads == 2 && m.forceReload && m.phase == WakePhase::Asleep);

        req.doubleTapEnabled = true;
        req.lidOpen = false;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.reloads == 2 && m.forceReload && m.phase == WakePhase::Asleep);
    }

    // 19. Phase-2 WillSleep -> PreSleep zero-dead-zone handoff (keepGestureInWillSleep == true):
    //     keeps display-sleep double-tap active across WillSleep until IOPlatformSleepAction,
    //     arms as soon as displayDark flips true after WillSleep, wakes on double-tap during
    //     the WillSleep window, and disarms immediately on lid close or toggle off.
    {
        FakeGestureHw hw;
        TouchWakeMachine m;
        WakeRequest req{};
        req.displayDark = false;
        req.systemAsleep = true;
        req.doubleTapEnabled = true;
        req.lidOpen = true;
        req.irqLive = true;
        req.keepGestureInWillSleep = true;

        // Power-key press delivers WillSleep ~15 ms before displayDark flips true: parks briefly.
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::Asleep && hw.sleepAcks == 1 && !hw.irqArmed);

        // Display turns dark while WillSleep is still pending: immediately arms gesture mode.
        req.displayDark = true;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::GestureArmed && hw.armGestureCalls == 1 && hw.irqArmed);

        // Double-tap during the 7..33 s WillSleep/darkwakelinger window triggers screen wake.
        hw.pendingEdges = 1;
        hw.nextGesture = GestureReadResult::DoubleTap;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.doubleTap.wakeRequests == 1 && m.doubleTap.wakeSuccesses == 1 && m.gestureWakeSent);

        // Closing the cover during WillSleep immediately disarms gesture mode and parks.
        req.lidOpen = false;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::Asleep && hw.disarmGestureCalls == 1 && !hw.irqArmed && !m.gestureWakeSent);

        // Already GestureArmed before idle WillSleep arrives: stays GestureArmed without re-arming.
        req.lidOpen = true;
        req.systemAsleep = false;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::GestureArmed && hw.armGestureCalls == 2);
        req.systemAsleep = true;
        assert(m.stepWithGesture(hw, req) == kAsleepWaitMs);
        assert(m.phase == WakePhase::GestureArmed && hw.armGestureCalls == 2 && hw.disarmGestureCalls == 1 && hw.irqArmed);
    }

    return 0;
}
