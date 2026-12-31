// SPDX-License-Identifier: BSD-2-Clause-Patent
// When a touch controller sleeps, is set up again and is read: the state machine behind a touch driver's thread, without hardware.
// ops.irqLatched() says whether a frame waits. With an edge interrupt that is the TLMM's latched status and never the pin's level: a
// line without a pull may rest low between pulses.
#pragma once
#include <stdint.h>

namespace sm8750touch {

enum class WakePhase : uint8_t {
    Active,
    Asleep,
    Wake,
    FwCheckOrReload,
    GestureArmed,
};

enum class GestureReadResult : uint8_t {
    NoWake,
    DoubleTap,
    BadChecksum,
    OtherId,
    Recovery,
};

struct DoubleTapDiag {
    uint32_t armAttempts = 0;
    uint32_t armSuccesses = 0;
    uint32_t armFailures = 0;
    uint32_t disarms = 0;
    uint32_t gestureIrqs = 0;
    uint32_t checksumRejects = 0;
    uint32_t nonDoubleTapIds = 0;
    uint32_t recoveryReports = 0;
    uint32_t wakeRequests = 0;
    uint32_t wakeSuccesses = 0;
    uint32_t wakeFailures = 0;
    uint32_t wakeDeduped = 0;
    uint8_t lastGestureId = 0;
    uint8_t lastGestureCode = 0;
    uint8_t lastArmAck = 0xff;
};

struct WakeRequest {
    bool displayDark = false;
    bool systemAsleep = false;
    bool doubleTapEnabled = false;
    bool lidOpen = false;
    bool irqLive = false;
    // Phase 2: caller owns IOPlatformSleepAction to take over SPI before DPU off, so keep
    // display-sleep gesture detection active across the WillSleep -> PreSleep window.
    bool keepGestureInWillSleep = false;
};

static constexpr unsigned kMaxDrainFrames = 8;

// Linux drivers/input/touchscreen/nt36536/nt36536.h NVT_TOUCH_ESD_CHECK_PERIOD (1500 ms).
static constexpr uint32_t kAwakeCheckMs = 1500;
// Bounded idle wait in healthy Active state when the interrupt is live (Sm8750Irq.h kWakeLogMs 60 s).
static constexpr uint32_t kActiveIdleWaitMs = 60000;
// Sm8750Irq.h kWakeLogMs 60 s idle window; zero SPI or GPIO polling while display is asleep.
static constexpr uint32_t kAsleepWaitMs = 60000;
// Sm8750Irq.h waitFor 20 ms fallback poll when the TLMM summary SPI is unavailable.
static constexpr uint32_t kFallbackPollMs = 20;
// Linux drivers/input/touchscreen/nt36536/nt36536.c 2 ms frame yield when latched burst exceeds 8 frames.
static constexpr uint32_t kDrainYieldMs = 2;

struct TouchWakeMachine {
    WakePhase phase = WakePhase::Active;
    bool forceReload = false;
    bool gestureWakeSent = false;
    bool gestureArmFailed = false;
    uint32_t sleeps = 0;
    uint32_t wakes = 0;
    uint32_t aliveChecks = 0;
    uint32_t aliveSkips = 0;
    uint32_t reloads = 0;
    uint32_t reloadFailures = 0;
    uint32_t drainedFrames = 0;
    DoubleTapDiag doubleTap{};

    constexpr bool asleep() const { return phase == WakePhase::Asleep; }
    constexpr bool gestureArmed() const { return phase == WakePhase::GestureArmed; }
    constexpr bool reloading() const
    {
        return phase == WakePhase::Wake || phase == WakePhase::FwCheckOrReload || forceReload;
    }

    void requestRecovery()
    {
        forceReload = true;
        if (phase == WakePhase::Active)
            phase = WakePhase::FwCheckOrReload;
    }

    // Advances the wake/active state machine by one bounded pass and returns the
    // deadline duration (ms) for assert_wait_deadline_with_leeway.
    template <class Ops>
    uint32_t step(Ops &ops, bool wantSleep, bool irqLive)
    {
        if (wantSleep) {
            if (phase != WakePhase::Asleep) {
                phase = WakePhase::Asleep;
                ++sleeps;
            }
            ops.onSleep();
            return kAsleepWaitMs;
        }

        if (phase == WakePhase::Asleep || phase == WakePhase::GestureArmed) {
            phase = WakePhase::Wake;
            // A controller's memory can still answer from before the sleep while the panel starts, so what it says now proves nothing:
            // always set it up again (as Linux drivers/input/touchscreen/nt36536/nt36536.c nvt_ts_resume).
            forceReload = true;
            ++wakes;
        }

        if (phase == WakePhase::Wake) {
            ops.maskAndClearIrq();
            phase = WakePhase::FwCheckOrReload;
        }

        if (phase == WakePhase::FwCheckOrReload) {
            bool ready = false;
            if (!forceReload) {
                ++aliveChecks;
                if (ops.checkFirmwareAlive()) {
                    ++aliveSkips;
                    ready = true;
                }
            }
            if (!ready) {
                if (ops.reloadFirmware()) {
                    ++reloads;
                    forceReload = false;
                    ready = true;
                } else {
                    ++reloadFailures;
                    forceReload = true;
                    return kAwakeCheckMs;
                }
            }
            phase = WakePhase::Active;
        }

        ops.syncPen();
        unsigned serviced = 0;
        while (serviced < kMaxDrainFrames && ops.irqLatched()) {
            ops.maskAndClearIrq();
            ++serviced;
            ++drainedFrames;
            if (!ops.readFrame()) {
                forceReload = true;
                phase = WakePhase::FwCheckOrReload;
                return kDrainYieldMs;
            }
        }
        if (ops.irqLatched()) return kDrainYieldMs;
        ops.armIrq();
        return !irqLive ? kFallbackPollMs : kActiveIdleWaitMs;
    }

    // Phase 1 display-off double-tap wake extension:
    // Arms ONLY when displayDark && !systemAsleep && doubleTapEnabled && lidOpen && irqLive.
    // Never polls while display is off; disarms immediately on system sleep, lid close, toggle off, or failure.
    template <class Ops>
    uint32_t stepWithGesture(Ops &ops, const WakeRequest &req)
    {
        if (!req.doubleTapEnabled) {
            // Allow a fresh arm attempt if the user toggles the setting off and back on.
            gestureArmFailed = false;
        }

        // System sleep: unless the caller keeps display-sleep gesture active until IOPlatformSleepAction
        // (keepGestureInWillSleep), immediately disarm gesture mode and ack sleep via onSleep().
        const bool holdGestureInWillSleep = req.systemAsleep && req.keepGestureInWillSleep && req.displayDark &&
                                            req.doubleTapEnabled && req.lidOpen && req.irqLive &&
                                            !gestureArmFailed && !forceReload;
        if (req.systemAsleep && !holdGestureInWillSleep) {
            if (phase == WakePhase::GestureArmed) {
                ops.disarmGesture();
                ++doubleTap.disarms;
            }
            gestureWakeSent = false;
            gestureArmFailed = false;
            return step(ops, true, req.irqLive);
        }

        // Display off while system remains awake.
        if (req.displayDark) {
            if (req.doubleTapEnabled && req.lidOpen && req.irqLive && !gestureArmFailed && forceReload) {
                // Dark wake after a panel reset cleared TDDI SRAM: reload firmware once so gesture mode
                // works during dark wake and is ready before the next s2idle PreSleep.
                ops.maskAndClearIrq();
                if (ops.reloadFirmware()) {
                    ++reloads;
                    forceReload = false;
                    phase = WakePhase::FwCheckOrReload;
                    return kDrainYieldMs;
                }
                ++reloadFailures;
                gestureArmFailed = true;
                return step(ops, true, req.irqLive);
            }
            const bool canArm = req.doubleTapEnabled && req.lidOpen && req.irqLive && !gestureArmFailed && !forceReload;
            if (!canArm) {
                if (phase == WakePhase::GestureArmed) {
                    ops.disarmGesture();
                    ++doubleTap.disarms;
                    gestureWakeSent = false;
                }
                return step(ops, true, req.irqLive);
            }

            if (phase != WakePhase::GestureArmed) {
                const bool wasSleeping = (phase == WakePhase::Asleep);
                ops.prepareGesture();
                ops.maskAndClearIrq();
                ++doubleTap.armAttempts;
                uint8_t ack = 0xff;
                if (!ops.armGestureMode(ack)) {
                    doubleTap.lastArmAck = ack;
                    ++doubleTap.armFailures;
                    gestureArmFailed = true;
                    gestureWakeSent = false;
                    return step(ops, true, req.irqLive);
                }
                doubleTap.lastArmAck = ack;
                ++doubleTap.armSuccesses;
                phase = WakePhase::GestureArmed;
                gestureWakeSent = false;
                if (!wasSleeping) ++sleeps;
                ops.maskAndClearIrq();
                ops.armIrq();
                return kAsleepWaitMs;
            }

            // Already GestureArmed: service latched IRQs only (zero polling while display is off).
            unsigned serviced = 0;
            while (serviced < kMaxDrainFrames && ops.irqLatched()) {
                ops.maskAndClearIrq();
                ++serviced;
                ++doubleTap.gestureIrqs;
                uint8_t id = 0, code = 0;
                const GestureReadResult res = ops.readGesture(id, code);
                switch (res) {
                    case GestureReadResult::Recovery:
                        ++doubleTap.recoveryReports;
                        ++doubleTap.disarms;
                        ops.disarmGesture();
                        forceReload = true;
                        gestureArmFailed = true;
                        gestureWakeSent = false;
                        return step(ops, true, req.irqLive);
                    case GestureReadResult::BadChecksum:
                        ++doubleTap.checksumRejects;
                        break;
                    case GestureReadResult::OtherId:
                        ++doubleTap.nonDoubleTapIds;
                        doubleTap.lastGestureId = id;
                        doubleTap.lastGestureCode = code;
                        break;
                    case GestureReadResult::NoWake:
                        doubleTap.lastGestureId = id;
                        doubleTap.lastGestureCode = code;
                        break;
                    case GestureReadResult::DoubleTap:
                        doubleTap.lastGestureId = id;
                        doubleTap.lastGestureCode = code;
                        if (gestureWakeSent) {
                            ++doubleTap.wakeDeduped;
                        } else {
                            ++doubleTap.wakeRequests;
                            if (ops.requestScreenWake()) {
                                ++doubleTap.wakeSuccesses;
                                gestureWakeSent = true;
                            } else {
                                ++doubleTap.wakeFailures;
                            }
                        }
                        break;
                }
            }
            if (ops.irqLatched()) return kDrainYieldMs;
            ops.armIrq();
            return kAsleepWaitMs;
        }

        // Display is on and system is awake: clear gesture flags and transition through Wake -> FwCheckOrReload.
        gestureArmFailed = false;
        gestureWakeSent = false;
        if (phase == WakePhase::GestureArmed) {
            ops.disarmGesture();
            ++doubleTap.disarms;
        }
        return step(ops, false, req.irqLive);
    }
};

}  // namespace sm8750touch
