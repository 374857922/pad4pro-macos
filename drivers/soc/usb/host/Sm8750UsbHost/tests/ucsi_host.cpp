// SPDX-License-Identifier: BSD-2-Clause-Patent
// The connector status and port notification codec (Ucsi.h), the port's witnesses and the role switch (PortRole.h).
#include "PortRole.h"
#include <cstdio>

using namespace sm8750ucsi;
using sm8750usbhost::PortWitnesses;
using sm8750usbhost::Role;
using sm8750usbhost::RoleSwitch;
using sm8750usbhost::SwitchAction;
static int failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static void put32(uint8_t *p, uint32_t v)
{
  for (unsigned i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i));
}

static void testCodec()
{
  // GET_CONNECTOR_STATUS: connected, provider, UFP, USB; orientation only from 2.0.
  uint8_t s[16] = {};
  put32(s, 1u << 14 | 1u << 16 | 1u << 19 | 1u << 20 | 1u << 21 | 2u << 29);
  s[10] = 1u << 6;
  ConnectorStatus st = decodeStatus(s, 16, 0x110);
  CHECK(st.connected && st.provider && st.partnerType == kPartnerUfp && (st.partnerFlags & kPartnerFlagUsb) && st.powerMode == kModeDefault &&
        st.orientation == -1);
  st = decodeStatus(s, 16, kV2_0);
  CHECK(st.orientation == 1);
  // The port notification: reverse, USB3 only, the DP SVID in the opcode's high half.
  uint8_t p[32] = {};
  put32(p, 0x800c);
  put32(p + 4, 1);
  put32(p + 8, 0x16 | 0xff01u << 16);
  p[12] = 0;
  p[13] = 1;
  p[14] = kMuxUsb3;
  p[16] = 0xd1; p[17] = 0x2d;
  p[20] = 0x43;
  PortNotification pn = decodePort(p, 32);
  CHECK(pn.ok && pn.full && pn.port == 0 && pn.orientation == 1 && pn.mux == kMuxUsb3 && pn.svid == kSvidDp && pn.vid == 0x2dd1 &&
        pn.dp == 0x43);
  CHECK(portOrientation(0) == 0 && portOrientation(1) == 1 && portOrientation(2) == -1);
  CHECK(decodePort(p, 14).ok == false);
  put32(p + 8, 0x15);
  CHECK(!decodePort(p, 32).ok);
}

// The role switch: the debounce, device at once, no second try after a failure, the deferral.
static void testRoleSwitch()
{
  RoleSwitch s;
  CHECK(s.step(Role::device, true, 0) == SwitchAction::none);
  CHECK(s.step(Role::host, true, 100) == SwitchAction::none);
  CHECK(s.deadline() == 1100);
  CHECK(s.step(Role::host, true, 1099) == SwitchAction::none);
  CHECK(s.step(Role::host, true, 1100) == SwitchAction::toHost);
  s.done(SwitchAction::toHost, true);
  CHECK(s.current == Role::host && s.deadline() == 0);
  CHECK(s.step(Role::host, true, 2000) == SwitchAction::none);
  CHECK(s.step(Role::device, false, 2001) == SwitchAction::toDevice);   // the unplug: at once
  s.done(SwitchAction::toDevice, true);
  CHECK(s.current == Role::device && s.toHost == 1 && s.toDevice == 1);
  CHECK(s.step(Role::none, true, 2100) == SwitchAction::none);   // an audio accessory: device mode stays armed
  // A dock: DFP first, then a UFP: the debounce runs from the swap.
  RoleSwitch d;
  d.step(Role::device, true, 0);
  d.step(Role::host, true, 300);
  CHECK(d.step(Role::device, true, 800) == SwitchAction::none);   // flapping back: the debounce restarts
  CHECK(d.step(Role::host, true, 900) == SwitchAction::none && d.deadline() == 1900);
  CHECK(d.step(Role::host, true, 1900) == SwitchAction::toHost);
  // A failed host attempt: not again until the partner goes away.
  d.done(SwitchAction::toHost, false);
  CHECK(d.current == Role::device && d.failedThisConnection && d.deadline() == 0);
  CHECK(d.step(Role::host, true, 10000) == SwitchAction::none);
  d.step(Role::device, false, 11000);
  CHECK(!d.failedThisConnection);
  d.step(Role::host, true, 12000);
  CHECK(d.step(Role::host, true, 13000) == SwitchAction::toHost);
  // Deferred (Sm8750Dwc3 still starting): asked again at the deferral's end.
  d.defer(15000);
  CHECK(d.deadline() == 15000);
  CHECK(d.step(Role::host, true, 14000) == SwitchAction::none);
  CHECK(d.step(Role::host, true, 15000) == SwitchAction::toHost);
}

static void sharedConnector() {
  Sm8750UsbcObservation s = {};
  s.version=SM8750_USBC_OBSERVATION_VERSION; s.owned=s.ready=s.valid=1;
  s.connector=1; s.seq=1; s.ucsi_version=0x110; s.status_bytes=9;
  s.updated_ms=100; s.expires_ms=15100;
  put32(s.status,0x202d5804); // a2b's confirmed non-PD DFP/sink status
  PortWitnesses w;
  CHECK(sm8750usbhost::observePort(w,s,100));
  auto v=sm8750usbhost::portView(w);
  CHECK(v.known && v.connected && v.vbus==0 && v.role.role==Role::device);
  CHECK(!v.orientation && w.ucsi.orientation==-1);
  // A UFP we supply: the host witness.
  put32(s.status,1u<<19 | 1u<<20 | 2u<<29);
  CHECK(sm8750usbhost::observePort(w,s,200));
  v=sm8750usbhost::portView(w); CHECK(v.vbus==1 && v.role.role==Role::host);
  put32(s.status,0); CHECK(sm8750usbhost::observePort(w,s,300));
  v=sm8750usbhost::portView(w); CHECK(v.known && !v.connected && !v.orientation);
  put32(s.status,0x202d5804); s.ucsi_version=0x200; s.status_bytes=11;
  for(unsigned reverse=0;reverse<2;++reverse) {
    s.status[10]=uint8_t(reverse<<6);
    CHECK(sm8750usbhost::observePort(w,s,400));
    CHECK(sm8750usbhost::portView(w).orientation==reverse+1);
  }
  for(unsigned bad=0;bad<7;++bad) {
    auto b=s;
    switch(bad) {case 0:b.valid=0;break;case 1:b.ready=0;break;case 2:b.owned=0;break;
      case 3:b.connector=2;break;case 4:b.status_bytes=8;break;
      case 5:b.version=2;break;case 6:b.expires_ms=399;break;}
    CHECK(!sm8750usbhost::observePort(w,b,400));
    v=sm8750usbhost::portView(w);
    CHECK(!v.known && v.role.role!=Role::host && !w.ucsi.valid);
  }
}
int main()
{
  sharedConnector();
  testCodec();
  testRoleSwitch();
  if (failures) return 1;
  std::printf("ucsi_host: ok\n");
  return 0;
}
