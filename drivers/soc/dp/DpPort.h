// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro, 751a0a12a6169c1af1d1d9f3e2b7ae2a8bd004cb
// SPDX-License-Identifier: BSD-2-Clause-Patent
// The DSP's USB-C port notifications (PMIC GLINK owner 0x800c, opcode 0x16): decoder, pin assignments, link budget and the
// per-port HPD state. No I/O; the power driver acknowledges each notification. Register facts: DpHw.h.
#pragma once
#include <stdint.h>
#include "DpHw.h"

namespace sm8750dp {

// ------------------------------------------------------------------------------------------------------------ the decoder
struct PortEvent {
  bool valid = false;
  const char *why = "";        // why not valid
  uint8_t port = 0, orientation = 0, mux = 0, pin = 0;   // orientation as sent (0 normal, 1 reverse, else none); pin 0..6 (0 none)
  uint16_t svid = 0, vid = 0, svidPayload = 0;           // svid: the header's (what Linux uses); svidPayload: the copy at @18
  bool dp = false;             // SVID DisplayPort
  bool hpd = false, irq = false;
  uint8_t ext = 0;             // the extended data byte @20 as sent
};
inline uint32_t le32At(const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
inline PortEvent decodePortEvent(const uint8_t *d, uint32_t length)
{
  PortEvent e;
  if (!d || length < 12) {
    e.why = "shorter than the GLINK header";
    return e;
  }
  const uint32_t owner = le32At(d), opcode = le32At(d + 8);
  if (le32At(d + 4) != 2 || owner != kPanOwner || (opcode & 0xffu) != kPanNotify) {
    e.why = "not a port notification (owner 0x800c, opcode 0x16)";
    return e;
  }
  if (length != kNotifyBytes) {   // pmic_glink_altmode_sc8280xp_notify takes exactly sizeof(struct usbc_notify)
    e.why = "not 32 bytes (Linux drops it)";
    return e;
  }
  e.port = d[12];
  e.orientation = d[13];
  e.mux = d[14];
  e.vid = uint16_t(d[16] | d[17] << 8);
  e.svidPayload = uint16_t(d[18] | d[19] << 8);
  e.svid = uint16_t(opcode >> 16);
  e.ext = d[20];
  if (e.port >= kPorts) {
    e.why = "port index above 2";
    return e;
  }
  e.dp = e.svid == kSvidDp;
  if (e.dp) {
    e.pin = e.ext & 0x3fu;
    e.hpd = (e.ext >> 6) & 1u;
    e.irq = (e.ext >> 7) & 1u;
  }
  e.valid = true;
  return e;
}

// ------------------------------------------------------------------------------------------------- the pin assignments
// Lanes and USB per pin (VESA DP Alt Mode; what msm and fsa4480 do with each): C and E carry DP on all four lanes (no USB 3: USB 2
// only), D and F two DP lanes beside USB 3. A and B are the legacy assignments: fsa4480_set refuses them and msm's QMP mux takes them as
// its USB3 + DP fallback, so they are not driven here either.
struct PinInfo {
  uint8_t lanes;
  bool usb3, supported;
};
inline PinInfo pinInfo(uint8_t pin)
{
  switch (pin) {
    case 1: return {4, false, false};
    case 2: return {2, true, false};
    case 3:
    case 5: return {4, false, true};
    case 4:
    case 6: return {2, true, true};
    default: return {0, true, false};
  }
}

// --------------------------------------------------------------------------------------------------------- the link budget
// 8b/10b: payload = lanes x rate x 8 / 10. A mode fits when pixel clock x bits per pixel stays within it (the blanking is in the pixel
// clock; MSA/TU overhead aside, which the stream level computes).
constexpr uint64_t payloadMbps(unsigned lanes, unsigned rateMbps) { return uint64_t(lanes) * rateMbps * 8 / 10; }
constexpr bool modeFits(uint32_t pixelKhz, unsigned bpp, unsigned lanes, unsigned rateMbps)
{
  return uint64_t(pixelKhz) * bpp <= payloadMbps(lanes, rateMbps) * 1000;
}

// ------------------------------------------------------------------------------------------------- the per-port state
struct PortState {
  bool seen = false;           // a valid notification arrived for this port
  bool attached = false;       // mux != no connection
  bool dp = false;             // in DisplayPort alt mode with a pin assignment (C..F, or A/B logged as unsupported)
  bool hpd = false;
  uint8_t mux = 0, orientation = 0xff, pin = 0;
  uint16_t svid = 0;
  uint32_t events = 0, irqs = 0, plugs = 0, unplugs = 0;
};
// What one notification changed (a bit set; the kext logs each).
enum : uint32_t {
  kChAttach = 1u << 0,         // mux from no connection to something
  kChDetach = 1u << 1,         // mux to no connection
  kChDpEnter = 1u << 2,        // DisplayPort alt mode entered (SVID DP with a connection and a pin assignment)
  kChDpExit = 1u << 3,         // left (SVID changed, the safe state, or detached)
  kChPin = 1u << 4,            // the pin assignment changed while in DP
  kChOrientation = 1u << 5,
  kChMux = 1u << 6,            // mux changed while attached (e.g. USB3 only -> USB3 + DP)
  kChHpdUp = 1u << 7,          // HPD high: a sink is there: plug (D3+: DPCD, EDID, training)
  kChHpdDown = 1u << 8,        // HPD low: unplug (the stream parked, the PHY down)
  kChIrqHpd = 1u << 9,         // IRQ_HPD while HPD high: the sink asks for attention (D3+: DPCD 0x200-0x205)
  kChIrqLow = 1u << 10,        // IRQ_HPD with HPD low (not a valid DP event: logged)
  kChUnsupportedPin = 1u << 11,// pin A, B or none in DP: not driven
  kChPinMuxMismatch = 1u << 12,// the pin's lane count does not match the mux (C/E with USB3 + DP, D/F with DP 4 lanes)
  kChRepeat = 1u << 13,        // nothing changed (a repeat, e.g. after the firmware's 13 s re-send)
};
struct PortStep {
  uint32_t changes = 0;
  PortState before, after;
};
// One notification into the port's state (Linux's worker order: orientation, then by SVID and mux, HPD with SVID DP).
inline PortStep portStep(PortState &s, const PortEvent &e)
{
  PortStep r;
  r.before = s;
  const bool attached = e.mux != kMuxNone;
  const bool dpMode = e.dp && attached;
  const PinInfo pin = pinInfo(e.pin);
  s.seen = true;
  s.events++;
  if (attached && !r.before.attached) r.changes |= kChAttach;
  if (!attached && r.before.attached) r.changes |= kChDetach;
  if (attached && r.before.attached && e.mux != r.before.mux) r.changes |= kChMux;
  if (r.before.seen && e.orientation != r.before.orientation && attached) r.changes |= kChOrientation;
  if (dpMode && !r.before.dp) r.changes |= kChDpEnter;
  if (!dpMode && r.before.dp) r.changes |= kChDpExit;
  if (dpMode && r.before.dp && e.pin != r.before.pin) r.changes |= kChPin;
  if (dpMode && !pin.supported) r.changes |= kChUnsupportedPin;
  if (dpMode && pin.supported && ((pin.lanes == 4) != (e.mux == kMuxDp4))) r.changes |= kChPinMuxMismatch;
  // HPD: reported with SVID DP, also in the safe state (SVID DP, no connection: an HPD-low report, Linux's special case).
  const bool hpd = attached && e.dp && e.hpd;
  if (hpd && !r.before.hpd) r.changes |= kChHpdUp;
  if (!hpd && r.before.hpd) r.changes |= kChHpdDown;
  if (e.dp && e.irq) r.changes |= hpd ? kChIrqHpd : kChIrqLow;
  s.attached = attached;
  s.dp = dpMode;
  s.hpd = hpd;
  s.mux = e.mux;
  s.orientation = e.orientation;
  s.pin = e.dp ? e.pin : 0;
  s.svid = e.svid;
  if (r.changes & kChHpdUp) s.plugs++;
  if (r.changes & kChHpdDown) s.unplugs++;
  if (r.changes & kChIrqHpd) s.irqs++;
  if (!(r.changes & ~(kChUnsupportedPin | kChPinMuxMismatch))) r.changes |= kChRepeat;
  r.after = s;
  return r;
}

// ------------------------------------------------------------------------------------------- what a plug would program
struct PlugPlan {
  bool drive = false;          // a supported pin in DP mode
  uint8_t lanes = 0;
  bool usb3 = true;
};
inline PlugPlan plugPlan(const PortState &s)
{
  PlugPlan p;
  if (!s.dp) return p;
  const PinInfo pin = pinInfo(s.pin);
  if (!pin.supported || s.orientation > 1 || ((pin.lanes == 4) != (s.mux == kMuxDp4))) return p;
  p.drive = true;
  p.lanes = pin.lanes;
  p.usb3 = pin.usb3;
  return p;
}

}  // namespace sm8750dp
