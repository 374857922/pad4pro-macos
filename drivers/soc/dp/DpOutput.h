// SPDX-License-Identifier: BSD-2-Clause-Patent
// What the port, the client and the system ask of the external display, made so: power, link, stream and scanout come up in that
// order and go down in the reverse one, after the client let go of the display. One thread; no allocation.
#pragma once
#include <Sm8750DpClient.h>
#include "DpHotplug.h"
#include "DpSource.h"

namespace sm8750dp {

struct DpDemand {
  PortState port;
  bool awake = false;      // a client, and no system sleep under way
  bool on = true;          // the client's display does not sleep
  Sm8750DpuTiming mode{};  // the one it chose
};

// CVT reduced blanking, as the monitors that have these sizes send them.
constexpr DpExternalTiming kTest1440p60{{2720, 2560, 32, 80, 48, true}, {1481, 1440, 5, 33, 3, false}, 241500000, 3928919};
constexpr DpExternalTiming kTest2160p60{{4000, 3840, 32, 80, 48, true}, {2222, 2160, 5, 54, 3, false}, 533250000, 3931939};

// Host supplies DpSource's Hw and
//   hold()                                        the display subsystem's power, waited for while wanted(); false: no DPU yet
//   scanout(Sm8750DpuOutputOp, timing or null)    the DPU's start, stop and release; false: it did not
//   power(on)                                     the PHY's rails and the controller's
//   sbu(dp, usb, orientation)                     the port's switch
//   plugged(display), unplugged()                 the client
template <class Host>
class DpOutput {
 public:
  explicit DpOutput(Host &host) : host_(host), source_(host) {}
  DpOutput(const DpOutput &) = delete;
  DpOutput &operator=(const DpOutput &) = delete;

  const DpExternalTiming *test = nullptr;   // streamed on an open link in place of what the port has

  DpHotplugStatus status() const { return status_; }
  DpLink link() const { return test ? kTestLink : hotplug_.link(); }
  const DpSource<Host> &source() const { return source_; }
  const Sm8750DpDisplay &display() const { return shown_; }
  // A new client knows no display.
  void clientChanged() { announced_ = false; }

  void reconcile(const DpDemand &demand)
  {
    const PlugPlan plan = test ? PlugPlan{.drive = true, .lanes = kTestLink.lanes, .usb3 = true} : plugPlan(demand.port);
    const PortState &port = demand.port;
    bool on = demand.on;
    Sm8750DpuTiming mode = demand.mode;
    if (!plan.drive || (!test && !port.hpd) || port.plugs != plugs_ || port.orientation != orientation_ || port.pin != pin_) {
      withdraw();
      down();
      hotplug_.hpd(*this, false, false, 0);
      failed_ = false;
      on = true;
      mode = {};
    }
    plugs_ = port.plugs;
    orientation_ = port.orientation;
    pin_ = port.pin;
    const bool irq = port.irqs != irqs_;
    irqs_ = port.irqs;
    if (!plan.drive || (!test && !port.hpd)) return;
    if (!on || !demand.awake) {
      down();
      failed_ = false;
      return;
    }
    if (!up_) {
      if (failed_ && !irq) return;
      if (!host_.hold()) return withdraw();   // not the sink's failure: the DPU's coming is another pass
      if (!up(plan)) {
        withdraw();
        down();
        failed_ = host_.wanted();
        return;
      }
    }
    if (test) {
      if (status_ != DpHotplugStatus::Active) status_ = testStream() ? DpHotplugStatus::Active : DpHotplugStatus::StreamFailed;
    } else {
      if (mode.width) hotplug_.choose(mode);
      status_ = hotplug_.hpd(*this, true, irq, plan.lanes);
    }
    if (status_ == DpHotplugStatus::Active) return announce();
    withdraw();
    if (!host_.wanted()) down();   // cut short: the next pass begins anew
  }

  // What DpHotplug asks.
  DpAuxStatus auxRead(uint32_t address, uint8_t *bytes, size_t size) { return source_.auxRead(address, bytes, size); }
  DpAuxStatus auxWrite(uint32_t address, const uint8_t *bytes, size_t size) { return source_.auxWrite(address, bytes, size); }
  DpAuxStatus readEdid(size_t offset, uint8_t *bytes, size_t size) { return source_.readEdid(offset, bytes, size); }
  bool setPhy(uint32_t rateKhz, unsigned lanes, bool enhanced, unsigned swing, unsigned preemphasis)
  {
    return source_.setPhy(rateKhz, lanes, enhanced, swing, preemphasis);
  }
  void setPattern(DpTrainingPattern pattern) { source_.setPattern(pattern); }
  void delayUs(unsigned us) { source_.delayUs(us); }
  bool startStream(DpLink link, const DpExternalTiming &timing)
  {
    const Sm8750DpuTiming scanned = dpuTiming(timing);
    return black_ = scanning_ = source_.videoOn(link, timing) && host_.scanout(kSm8750DpuOutputStart, &scanned);
  }
  // msm's order: the sink told, the DPU stopped at a frame's end, then the clocks it ran on.
  void teardown()
  {
    source_.videoIdle();
    if (scanning_) host_.scanout(kSm8750DpuOutputStop, nullptr);
    scanning_ = false;
    source_.linkOff();
  }

 private:
  static constexpr DpLink kTestLink{kDpHbr3Khz, 2};
  static constexpr unsigned kCapsTries = 15, kCapsRetryMs = 150;   // dp_display.c DP_SINK_CAPS_RETRIES, _DELAY_MS
  static constexpr uint32_t kSetPower = 0x600;

  Host &host_;
  DpSource<Host> source_;
  DpHotplug hotplug_;
  DpHotplugStatus status_ = DpHotplugStatus::Disconnected;
  Sm8750DpDisplay shown_{};
  uint32_t plugs_ = 0, irqs_ = 0;
  uint8_t orientation_ = 0xff, pin_ = 0;
  bool up_ = false, failed_ = false, scanning_ = false, announced_ = false;
  bool black_ = false;   // started, and the client does not know yet

  // Everything AUX needs, and an answer on it.
  bool up(const PlugPlan &plan)
  {
    up_ = true;
    const uint8_t side = test ? 0 : orientation_;
    if (!host_.power(true) || !source_.open(plan.usb3, side == 1)) return false;
    if (test) return true;
    if (!host_.sbu(true, plan.usb3, side)) return false;
    // msm_dp_display_process_hpd_high; msm_dp_aux_link_power_up.
    uint8_t revision = 0, power = 0;
    for (unsigned i = 0; source_.auxRead(0, &revision, 1) != DpAuxStatus::Ack; ++i) {
      if (i == kCapsTries || !host_.wanted()) return false;
      host_.sleepMs(kCapsRetryMs);
    }
    if (revision >= 0x11 && source_.auxRead(kSetPower, &power, 1) == DpAuxStatus::Ack) {
      power = uint8_t((power & ~7u) | 1);
      for (unsigned i = 0; i < 3; ++i) {
        const DpAuxStatus woke = source_.auxWrite(kSetPower, &power, 1);
        host_.sleepMs(1);
        if (woke == DpAuxStatus::Ack) break;
      }
    }
    return true;
  }

  void down()
  {
    if (!up_) return;
    if (test) teardown();
    else hotplug_.suspend(*this);
    status_ = DpHotplugStatus::Disconnected;
    source_.close();
    if (!test) host_.sbu(false, true, orientation_);
    host_.power(false);
    host_.scanout(kSm8750DpuOutputRelease, nullptr);
    up_ = false;
  }

  bool testStream()
  {
    if (source_.setPhy(kTestLink.rateKhz, kTestLink.lanes, true, 0, 0) && startStream(kTestLink, *test)) return true;
    teardown();
    return false;
  }

  void withdraw()
  {
    if (announced_) host_.unplugged();
    announced_ = false;
  }

  void announce()
  {
    Sm8750DpDisplay d{};
    auto add = [&d](const DpExternalTiming &t, uint32_t id) { d.modes[d.count++] = {dpuTiming(t), id, t.refresh16_16}; };
    if (test) {
      d = {.vendor = "TST", .name = "DisplayPort"};
      add(*test, DpExternalModes::kFirstTimingId);
    } else {
      const EdidInfo &e = hotplug_.edid();
      const DpExternalModes &m = hotplug_.modes();
      static_assert(sizeof d.vendor == sizeof e.manufacturer && sizeof d.name == sizeof e.name && DpExternalModes::kMaxModes == d.kModes);
      for (size_t i = 0; i < sizeof d.vendor; ++i) d.vendor[i] = e.manufacturer[i];
      for (size_t i = 0; i < sizeof d.name; ++i) d.name[i] = e.name[i];
      d.product = e.productCode;
      d.serial = e.serial;
      d.week = e.week;
      d.year = e.year;
      d.widthMm = e.widthMm;
      d.heightMm = e.heightMm;
      for (size_t i = 0; i < m.count; ++i) add(m.modes[i], m.timingId(i));
      d.current = uint32_t(hotplug_.mode());
    }
    shown_.current = d.current;
    const bool known = announced_ && d == shown_;
    if (known && !black_) return;
    if (!known) withdraw();
    black_ = false;
    shown_ = d;
    announced_ = true;
    host_.plugged(shown_);
  }
};

}  // namespace sm8750dp
