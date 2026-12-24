// SPDX-License-Identifier: BSD-2-Clause-Patent
// What the port's witnesses say together, and the role switch between Sm8750Dwc3's device mode and our host mode. Portable, no I/O.
//   witnesses  UCSI's connector status (connected, partner type, power direction, the 2.x orientation bit) and the DSP's port
//              notification (orientation and mux state). The role follows the partner type: a UFP (or a powered cable + UFP) ->
//              host, anything else and nothing -> device (the debug cable always finds Sm8750Dwc3 armed).
//   switch     host once the decision has read host for the debounce (1 s: a dock's data-role swap settles first), device at once
//              when it reads anything else (an unplug gives the port back to the debug cable without delay); a failed host attempt
//              is not repeated until the partner goes away.
//   session    what the switch acts on (PortSession): the committed status, held while a status is in flight; a detach UCSI
//              confirmed ends the connection.
#pragma once
#include "Ucsi.h"
#include "Sm8750UsbcContract.h"
#include "../../../power/UsbcWake.h"   // ErhaiPower's USB-C presence word

namespace sm8750usbhost {

enum class Role : uint8_t { none, device, host };
inline const char *roleName(Role r) { return r == Role::host ? "host" : r == Role::device ? "device" : "none"; }
struct RoleDecision {
  Role role = Role::none;
  const char *why = "";
};
inline RoleDecision decideRole(const sm8750ucsi::ConnectorStatus &s)
{
  using namespace sm8750ucsi;
  if (!s.valid) return {Role::device, "no connector status: device mode (the debug cable's default)"};
  if (!s.connected) return {Role::device, "nothing connected (device mode stays armed for the debug cable)"};
  switch (s.partnerType) {
    case kPartnerUfp:
    case kPartnerCableUfp: return {Role::host, "the partner is a UFP (a peripheral, a hub or a dock's data side)"};
    case kPartnerDfp: return {Role::device, "the partner is a DFP (a computer)"};
    case kPartnerDebug: return {Role::device, "a debug accessory"};
    case kPartnerAudio: return {Role::none, "an audio accessory (no USB data)"};
    default: return {Role::device, "no USB partner on the data lines"};
  }
}

struct PortWitnesses {
  bool ucsiReady = false;            // the UCSI client is ready and its status valid
  uint16_t ucsiVersion = 0;
  sm8750ucsi::ConnectorStatus ucsi;
  bool panSeen = false;              // a port notification for port 0 since the generation began
  sm8750ucsi::PortNotification pan;
};

// Use only the owner's committed snapshot; expired/invalid data cannot leave
// an old host-role witness armed. UCSI 1.x does not report orientation.
inline bool observePort(PortWitnesses &w, const Sm8750UsbcObservation &s, uint64_t now)
{
  w.ucsiReady = sm8750_usbc_observation_fresh(&s, now);
  w.ucsiVersion = s.ucsi_version;
  w.ucsi = w.ucsiReady ? sm8750ucsi::decodeStatus(s.status, s.status_bytes, s.ucsi_version)
                       : sm8750ucsi::ConnectorStatus();
  return w.ucsiReady;
}

struct PortView {
  RoleDecision role;
  bool known = false;                // some witness says whether a cable is in
  bool connected = false;
  int vbus = -1;                     // 1 we source VBUS (UCSI's provider), 0 we sink, -1 unknown
  unsigned ucsiO = 0, panO = 0;      // each witness: 0 unknown, 1 normal, 2 reverse
  unsigned orientation = 0;          // UCSI's (2.x), else the port notification's
  bool agree = true;
};

inline unsigned witness(int o) { return o == 0 ? 1 : o == 1 ? 2 : 0; }

inline PortView portView(const PortWitnesses &w)
{
  PortView v;
  v.role = decideRole(w.ucsi);
  if (w.ucsi.valid) {
    v.known = true;
    v.connected = w.ucsi.connected;
    if (v.connected) v.vbus = w.ucsi.provider ? 1 : 0;
  } else if (w.panSeen) {
    v.known = true;
    v.connected = w.pan.mux != sm8750ucsi::kMuxNone;
  }
  if (!v.connected) return v;
  v.ucsiO = w.ucsi.valid ? witness(w.ucsi.orientation) : 0;
  v.panO = w.panSeen && w.pan.mux != sm8750ucsi::kMuxNone ? witness(sm8750ucsi::portOrientation(w.pan.orientation)) : 0;
  v.orientation = v.ucsiO ? v.ucsiO : v.panO;
  v.agree = !v.ucsiO || !v.panO || v.ucsiO == v.panO;
  return v;
}

// The host witness: a fresh view, a cable in and the decision host (the partner is a UFP, or a powered cable + UFP). The data role
// is not the power direction: a dock or hub with its own supply powers the tablet and is still a USB peripheral (Linux's Type-C
// class keeps the two roles apart; ucsi_glink reports them as separate fields), so either direction qualifies once it is known.
inline bool hostGate(bool fresh, const PortView &v)
{
  return fresh && v.known && v.connected && v.role.role == Role::host && v.vbus >= 0;
}

// ------------------------------------------------------------------------------------------------------------ the session
// The port as the host session follows it. Linux sets the USB role only from a connector status read after a connector change
// (ucsi.c ucsi_handle_connector_change -> ucsi_partner_change) or at UCSI's registration (ucsi_init); a command's completion, a
// failed read and the PPM going away (ucsi_unregister) leave the role as it is. So a fresh snapshot replaces the committed view and
// one that is not fresh (a notification pending, the link down or quarantined) leaves it standing. ErhaiPower's presence word
// (UsbcWake.h) counts the detaches UCSI confirmed: a change ends the connection, also when no pass saw the port empty (plugged in
// again within one status read, or while UCSI was away).
struct PortSession {
  bool host = false;                 // the committed view's host witness (hostGate)
  bool connected = false;            // and whether a partner is in
  bool counted = false;              // the presence word was read
  uint32_t detaches = 0;             // its detach count then

  // One pass: the snapshot's freshness, its view and the presence word as read (nullptr: not published yet).
  // Whether a detach came since the last pass.
  bool follow(bool fresh, const PortView &v, const uint32_t *presence)
  {
    if (fresh) {
      host = hostGate(true, v);
      connected = v.connected;
    }
    if (!presence) return false;
    const uint32_t n = erhaipower::UsbcPresence::detaches(*presence);
    const bool detached = counted && n != detaches;
    counted = true;
    detaches = n;
    return detached;
  }
};

// ------------------------------------------------------------------------------------------------------------ the switch
enum class SwitchAction : uint8_t { none, toHost, toDevice };
struct RoleSwitch {
  static constexpr uint32_t kDebounceMs = 1000;
  Role current = Role::device;       // the controller's role as we left it (device: Sm8750Dwc3's or the firmware's)
  Role wanted = Role::device;
  uint64_t wantedSince = 0;
  bool failedThisConnection = false; // a host attempt failed: not again until the partner goes away
  bool deferred = false;             // the device side asked us to wait (Sm8750Dwc3 still starting): retry at deferUntil
  uint64_t deferUntil = 0;
  uint32_t toHost = 0, toDevice = 0, failures = 0;

  // The decision of this moment (none: device mode stays armed, as device), whether a cable is in. Returns what to do now.
  SwitchAction step(Role decided, bool connected, uint64_t now)
  {
    const Role want = decided == Role::host ? Role::host : Role::device;
    if (want != wanted) {
      wanted = want;
      wantedSince = now;
    }
    if (!connected) failedThisConnection = false;
    if (current == Role::host && wanted != Role::host) return SwitchAction::toDevice;
    if (current == Role::device && wanted == Role::host && !failedThisConnection && now - wantedSince >= kDebounceMs &&
        (!deferred || now >= deferUntil))
      return SwitchAction::toHost;
    return SwitchAction::none;
  }
  // The action's outcome. A host attempt that failed leaves the controller in device mode (the kext returned it).
  void done(SwitchAction a, bool ok)
  {
    deferred = false;
    if (a == SwitchAction::toHost) {
      if (ok) {
        current = Role::host;
        toHost++;
      } else {
        failedThisConnection = true;
        failures++;
      }
    } else if (a == SwitchAction::toDevice) {
      current = Role::device;
      toDevice++;
      if (!ok) failures++;
    }
  }
  // A detach UCSI confirmed: the next connection starts clean, and a host decision standing at once (a partner plugged in again
  // within one status read) waits its own debounce.
  void detached(uint64_t now)
  {
    failedThisConnection = false;
    wantedSince = now;
  }
  // The device side is not ready to hand over yet: ask again later.
  void defer(uint64_t until)
  {
    deferred = true;
    deferUntil = until;
  }
  // When step() must run again on its own (the debounce's end, a deferred retry); 0 none.
  uint64_t deadline() const
  {
    if (current != Role::device || wanted != Role::host || failedThisConnection) return 0;
    const uint64_t t = wantedSince + kDebounceMs;
    return deferred && deferUntil > t ? deferUntil : t;
  }
};

}  // namespace sm8750usbhost
