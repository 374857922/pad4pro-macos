// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang. The controller lent to host mode, from the release asked of Sm8750Dwc3 to the reclaim.
#pragma once
#include <stdint.h>
namespace sm8750usbhost {
enum class LoanPhase : uint8_t { idle, starting, host, returning, device };
enum class LoanEnd : uint8_t { none, unplug, role };
struct ControllerLoan {
  LoanPhase phase = LoanPhase::idle;
  LoanEnd endReason = LoanEnd::none;
  bool latched = false;   // this connection had its loan
  bool begin()
  {
    if (latched || (phase != LoanPhase::idle && phase != LoanPhase::device)) return false;
    endReason = LoanEnd::none;
    latched = true;
    phase = LoanPhase::starting;
    return true;
  }
  void started() { if (phase == LoanPhase::starting) phase = LoanPhase::host; }
  // connected and hostRole: the port as the session holds it (PortRole.h PortSession), which a status in flight leaves standing.
  LoanEnd end(bool connected, bool hostRole)
  {
    if (phase != LoanPhase::starting && phase != LoanPhase::host) return LoanEnd::none;
    const LoanEnd e = !connected ? LoanEnd::unplug : !hostRole ? LoanEnd::role : LoanEnd::none;
    if (e != LoanEnd::none) endReason = e;
    return e;
  }
  bool returning()
  {
    if (phase != LoanPhase::starting && phase != LoanPhase::host) return false;
    phase = LoanPhase::returning;
    return true;
  }
  // reclaimed: the gadget runs again. When it does not, the next connection's loan asks for it once more. A data-role swap may swap
  // back on the same connection (ucsi.c ucsi_partner_change).
  void returned(bool reclaimed)
  {
    phase = LoanPhase::device;
    if (reclaimed && endReason == LoanEnd::role) latched = false;
  }
  void disconnected() { if (phase == LoanPhase::device || phase == LoanPhase::idle) latched = false; }
};
inline const char *loanEndName(LoanEnd e) { return e == LoanEnd::unplug ? "unplug" : e == LoanEnd::role ? "role" : "none"; }
}  // namespace sm8750usbhost
