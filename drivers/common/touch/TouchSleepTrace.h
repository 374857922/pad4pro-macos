// SPDX-License-Identifier: BSD-2-Clause-Patent
// Stage-1 deep-sleep wake diagnostics for NT36536 touch controllers.
// Header-only, kernel- and host-safe, zero heap allocation, no coordinates.
// Power callbacks only touch the inbox under the existing sleep-reference lock; all snapshots and
// IORegistry publishing happen in the single worker thread while powered.
#pragma once
#include <stdint.h>

namespace sm8750touch {

enum class SleepPhase : uint32_t {
    Awake = 0,
    DisplayOffOnly = 1,
    WillSleepPending = 2,
    SystemSleepAcked = 3,
    Resuming = 4,
};

enum class SleepOutcome : uint32_t {
    None = 0,
    WillSleepPending = 1,
    Acked = 2,
    WillNotSleep = 3,
    HasPoweredOn = 4,
};

enum class PreArmedKind : uint32_t {
    None = 0,
    HardwareGesture = 1,
    SoftwareDoubleTap = 2,
};

enum class PreFwAliveKind : uint32_t {
    Dead = 0,
    Alive = 1,
    NotSampled = 2,
};

enum class ReloadOutcome : uint32_t {
    NotStarted = 0,
    Succeeded = 1,
    Failed = 2,
    SkippedAlive = 3,
};

struct PreSleepSnapshot {
    PreArmedKind armed = PreArmedKind::None;
    uint32_t mode = 0;
    uint32_t lidOpen = 0;
    uint32_t irqEnabled = 0;
    uint32_t irqLatched = 0;
    uint32_t gpioLevel = 0;
    uint64_t irqCount = 0;
    PreFwAliveKind fwAlive = PreFwAliveKind::NotSampled;
    uint32_t resetState = 0;
    uint32_t gestureAck = 0xffu;
};

struct PostWakeSnapshot {
    uint32_t lidOpen = 0;
    uint32_t irqEnabled = 0;
    uint32_t irqLatched = 0;
    uint32_t gpioLevel = 0;
    uint64_t irqCount = 0;
};

struct TouchSleepTrace {
    enum : uint32_t {
        kEndNone = 0,
        kEndWillNotSleep = 1,
        kEndHasPoweredOn = 2,
    };

    // Cumulative counters.
    uint32_t cycle = 0;
    uint32_t displayOffCount = 0;
    uint32_t ackCount = 0;
    uint32_t poweredOnCount = 0;
    uint32_t willNotSleepCount = 0;

    // Current / latest cycle state.
    SleepPhase phase = SleepPhase::Awake;
    SleepOutcome outcome = SleepOutcome::None;
    uint64_t willSleepMs = 0;
    uint64_t endMs = 0;
    uint32_t ackDelayMs = 0;
    uint32_t durationMs = 0;

    // Pre-sleep snapshot (captured in worker before disarm/mask and ack).
    bool preValid = false, postValid = false;
    PreSleepSnapshot pre{};
    uint32_t preDisarmed = 0;

    // Post-wake snapshot (captured in worker after HasPoweredOn/WillNotSleep, before latch clear).
    PostWakeSnapshot post{};

    // Post-resume firmware reload tracking.
    ReloadOutcome reloadResult = ReloadOutcome::NotStarted;
    uint32_t reloadAttempts = 0;
    uint32_t reloadMs = 0;

    // ---- Power callback entry points (caller holds screen.lock; no SPI/GPIO/IOLog) ----
    void recordWillSleep(uint64_t nowMs)
    {
        ++inbox_.willSleepSeq;
        inbox_.willSleepMs = nowMs;
    }

    void recordWillNotSleep(uint64_t nowMs)
    {
        recordEnd(kEndWillNotSleep, nowMs);
    }

    void recordHasPoweredOn(uint64_t nowMs)
    {
        recordEnd(kEndHasPoweredOn, nowMs);
    }

    // ---- Worker-context methods (single thread only) ----
    void consumeInbox()
    {
        // Same short critical section as the power callback. No spinning if a
        // lower-priority writer is preempted by the IRQ worker.
        const InboxSnap snap = inbox_;
        bool changed = false;
        if (snap.poweredOnCount != poweredOnCount) {
            poweredOnCount = snap.poweredOnCount;
            changed = true;
        }
        if (snap.willNotSleepCount != willNotSleepCount) {
            willNotSleepCount = snap.willNotSleepCount;
            changed = true;
        }

        if (snap.willSleepSeq != seenWillSleepSeq_) {
            seenWillSleepSeq_ = snap.willSleepSeq;
            beginCycle(snap.willSleepSeq, snap.willSleepMs);
            changed = true;
        }

        if (snap.endSeq != seenEndSeq_) {
            seenEndSeq_ = snap.endSeq;
            if (cycle != 0 && snap.endForSeq == cycle && !endedThisCycle_) {
                endedThisCycle_ = true;
                endMs = snap.endMs;
                durationMs = elapsedMs(endMs, willSleepMs);
                awaitingAck_ = false;
                needsPreSnap_ = false;
                needsPostSnap_ = true;
                if (snap.endKind == kEndHasPoweredOn) {
                    outcome = SleepOutcome::HasPoweredOn;
                    awaitingReload_ = true;
                    phase = SleepPhase::Resuming;
                } else if (snap.endKind == kEndWillNotSleep) {
                    outcome = SleepOutcome::WillNotSleep;
                    // Only expect a reload if the worker actually parked/acked sleep.
                    awaitingReload_ = ackedThisCycle_;
                    phase = awaitingReload_ ? SleepPhase::Resuming : SleepPhase::Awake;
                }
                changed = true;
            }
        }

        if (changed) ++revision_;
    }

    bool needsPreSnapshot() const { return needsPreSnap_; }
    bool needsPostSnapshot() const { return needsPostSnap_; }
    bool awaitingAck() const { return awaitingAck_; }
    bool awaitingReload() const { return awaitingReload_; }

    void recordPreSnapshot(const PreSleepSnapshot &snap)
    {
        if (!needsPreSnap_) return;
        preValid = true;
        pre = snap;
        needsPreSnap_ = false;
        ++revision_;
    }

    void onAck(uint64_t nowMs, bool disarmedGesture)
    {
        if (!awaitingAck_) return;
        awaitingAck_ = false;
        ackedThisCycle_ = true;
        ++ackCount;
        ackDelayMs = elapsedMs(nowMs, willSleepMs);
        preDisarmed = disarmedGesture ? 1u : 0u;
        outcome = SleepOutcome::Acked;
        phase = SleepPhase::SystemSleepAcked;
        ++revision_;
    }

    void recordPostSnapshot(const PostWakeSnapshot &snap)
    {
        if (!needsPostSnap_) return;
        postValid = true;
        post = snap;
        needsPostSnap_ = false;
        ++revision_;
    }

    void onReloadResult(bool ok, uint64_t nowMs)
    {
        if (!awaitingReload_) return;
        ++reloadAttempts;
        if (ok) {
            reloadResult = ReloadOutcome::Succeeded;
            reloadMs = elapsedMs(nowMs, endMs);
            awaitingReload_ = false;
        } else {
            reloadResult = ReloadOutcome::Failed;
        }
        ++revision_;
    }

    void onReloadSkippedAlive(uint64_t nowMs)
    {
        if (!awaitingReload_) return;
        reloadResult = ReloadOutcome::SkippedAlive;
        reloadMs = elapsedMs(nowMs, endMs);
        awaitingReload_ = false;
        ++revision_;
    }

    // Updates display-off-only vs awake phase without affecting active system-sleep phases.
    void onDisplayState(bool displayDark, bool systemAsleep)
    {
        bool changed = false;
        if (displayDark && !prevDisplayDark_ && !systemAsleep) {
            ++displayOffCount;
            changed = true;
        }
        prevDisplayDark_ = displayDark;

        if (!systemAsleep && !awaitingAck_) {
            const SleepPhase target = awaitingReload_
                ? SleepPhase::Resuming
                : (displayDark ? SleepPhase::DisplayOffOnly : SleepPhase::Awake);
            if (phase != target) {
                phase = target;
                changed = true;
            }
        }
        if (changed) ++revision_;
    }

    bool needsPublish() const { return publishedRevision_ != revision_; }
    void markPublished() { publishedRevision_ = revision_; }

private:
    struct InboxSnap {
        uint32_t willSleepSeq;
        uint64_t willSleepMs;
        uint32_t endSeq;
        uint32_t endForSeq;
        uint32_t endKind;
        uint64_t endMs;
        uint32_t poweredOnCount;
        uint32_t willNotSleepCount;
    };

    static uint32_t elapsedMs(uint64_t end, uint64_t start)
    {
        if (end <= start) return 0;
        const uint64_t diff = end - start;
        return diff > 0xffffffffULL ? 0xffffffffu : uint32_t(diff);
    }

    void recordEnd(uint32_t kind, uint64_t nowMs)
    {
        if (kind == kEndHasPoweredOn) ++inbox_.poweredOnCount;
        if (kind == kEndWillNotSleep) ++inbox_.willNotSleepCount;
        if (inbox_.willSleepSeq == 0 || inbox_.endForSeq == inbox_.willSleepSeq) return;
        ++inbox_.endSeq;
        inbox_.endForSeq = inbox_.willSleepSeq;
        inbox_.endKind = kind;
        inbox_.endMs = nowMs;
    }

    void beginCycle(uint32_t seq, uint64_t tsMs)
    {
        cycle = seq;
        willSleepMs = tsMs;
        endMs = 0;
        ackDelayMs = 0;
        durationMs = 0;
        preValid = postValid = false;
        pre = PreSleepSnapshot{};
        preDisarmed = 0;
        post = PostWakeSnapshot{};
        reloadResult = ReloadOutcome::NotStarted;
        reloadAttempts = 0;
        reloadMs = 0;
        outcome = SleepOutcome::WillSleepPending;
        phase = SleepPhase::WillSleepPending;
        needsPreSnap_ = true;
        needsPostSnap_ = false;
        awaitingAck_ = true;
        ackedThisCycle_ = false;
        endedThisCycle_ = false;
        awaitingReload_ = false;
    }

    InboxSnap inbox_{};

    // Worker-only bookkeeping.
    uint32_t seenWillSleepSeq_ = 0;
    uint32_t seenEndSeq_ = 0;
    bool needsPreSnap_ = false;
    bool needsPostSnap_ = false;
    bool awaitingAck_ = false;
    bool ackedThisCycle_ = false;
    bool endedThisCycle_ = false;
    bool awaitingReload_ = false;
    bool prevDisplayDark_ = false;
    uint32_t revision_ = 1;
    uint32_t publishedRevision_ = 0;
};

}  // namespace sm8750touch
