// SPDX-License-Identifier: BSD-2-Clause-Patent
// What ErhaiPower hands on of the DSP's USB-C port: the UCSI connector status (Sm8750UsbcContract.h) and the port notifications
// (owner 0x800c). Portable, no I/O. Specification: the UCSI specification (Intel, revisions 1.2 and 2.0), GET_CONNECTOR_STATUS, and as
// described behaviour Linux drivers/soc/qcom/pmic_glink_altmode.c (GPL-2.0, read, nothing copied).
#pragma once
#include <stdint.h>

namespace sm8750ucsi {

constexpr uint32_t kOwnerPort = 0x800c, kOpPortNotify = 0x16;
constexpr uint16_t kV2_0 = 0x0200;
inline uint32_t get32(const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
inline uint16_t get16(const uint8_t *p) { return uint16_t(p[0] | p[1] << 8); }

// ----------------------------------------------------------------------------------------------- GET_CONNECTOR_STATUS
// Bits 15:0 the changes since the last acknowledgement, 18:16 the power operation mode, 19 connected, 20 power direction (1: we are
// the provider: we source VBUS), 28:21 the partner flags (21 USB, 22 alternate mode), 31:29 the partner type, 63:32 the request data
// object, 65:64 the battery charging status; 1.2: 85:70 the partner's PD revision; 2.0: 86 orientation (1 reverse), 87 sink path.
enum PowerMode : uint8_t { kModeNone = 0, kModeDefault = 1, kModeBc = 2, kModePd = 3, kModeTypec1_5 = 4, kModeTypec3_0 = 5 };
enum PartnerType : uint8_t { kPartnerNone = 0, kPartnerDfp = 1, kPartnerUfp = 2, kPartnerCable = 3, kPartnerCableUfp = 4,
                             kPartnerDebug = 5, kPartnerAudio = 6 };
constexpr uint8_t kPartnerFlagUsb = 1u << 0, kPartnerFlagAltMode = 1u << 1;
struct ConnectorStatus {
  bool valid = false;
  uint8_t powerMode = 0, partnerFlags = 0, partnerType = 0;
  bool connected = false, provider = false;
  int orientation = -1;      // UCSI 2.0 and later only: 0 normal, 1 reverse; -1 not reported (1.x)
};
// A bit field of the little-endian structure in m (bytes long).
inline uint32_t bits(const uint8_t *m, unsigned bytes, unsigned offset, unsigned size)
{
  uint32_t v = 0;
  for (unsigned i = 0; i < size; ++i) {
    const unsigned b = offset + i;
    if (b / 8 < bytes && (m[b / 8] >> (b % 8)) & 1u) v |= 1u << i;
  }
  return v;
}
inline ConnectorStatus decodeStatus(const uint8_t *m, unsigned bytes, uint16_t version)
{
  ConnectorStatus s;
  s.valid = true;
  s.powerMode = uint8_t(bits(m, bytes, 16, 3));
  s.connected = bits(m, bytes, 19, 1) != 0;
  s.provider = bits(m, bytes, 20, 1) != 0;
  s.partnerFlags = uint8_t(bits(m, bytes, 21, 8));
  s.partnerType = uint8_t(bits(m, bytes, 29, 3));
  if (version >= kV2_0 && bytes >= 11) s.orientation = int(bits(m, bytes, 86, 1));
  return s;
}
inline const char *partnerTypeName(uint8_t t)
{
  switch (t) {
    case kPartnerDfp: return "DFP";
    case kPartnerUfp: return "UFP";
    case kPartnerCable: return "powered cable";
    case kPartnerCableUfp: return "powered cable + UFP";
    case kPartnerDebug: return "debug accessory";
    case kPartnerAudio: return "audio accessory";
    default: return "none";
  }
}
inline const char *powerModeName(uint8_t m)
{
  switch (m) {
    case kModeDefault: return "USB default";
    case kModeBc: return "BC 1.2";
    case kModePd: return "PD";
    case kModeTypec1_5: return "Type-C 1.5 A";
    case kModeTypec3_0: return "Type-C 3.0 A";
    default: return "none";
  }
}

// ------------------------------------------------------------------------------------------------- the port notification
// Owner 0x800c, opcode 0x16 in the low byte, the SVID in bits 31:16; then the port, the orientation (0 normal, 1 reverse, else none),
// the mux state, a reserved byte, the VID and SVID (16 bits each), 8 bytes of DP (pin assignment 5:0, HPD state 6, HPD IRQ 7) or TBT
// data, and a reserved word: 32 bytes (Linux checks that length; the first three bytes are read from any notification of 15 or more).
enum Mux : uint8_t { kMuxNone = 0, kMuxUsb3 = 1, kMuxDp4 = 2, kMuxUsb3Dp = 3, kMuxTunnel = 4 };
constexpr uint16_t kSvidDp = 0xff01, kSvidTbt = 0x8087;
struct PortNotification {
  bool ok = false, full = false;
  uint8_t port = 0, orientation = 0, mux = 0, dp = 0;
  uint16_t svid = 0, vid = 0;
};
inline PortNotification decodePort(const uint8_t *d, uint32_t length)
{
  PortNotification p;
  if (!d || length < 15 || get32(d) != kOwnerPort || (get32(d + 8) & 0xffu) != kOpPortNotify) return p;
  p.ok = true;
  p.svid = uint16_t(get32(d + 8) >> 16);
  p.port = d[12];
  p.orientation = d[13];
  p.mux = d[14];
  if (length >= 32) {
    p.full = true;
    p.vid = get16(d + 16);
    p.dp = d[20];
  }
  return p;
}
inline const char *muxName(uint8_t m)
{
  switch (m) {
    case kMuxNone: return "no connection";
    case kMuxUsb3: return "USB3 only";
    case kMuxDp4: return "DP 4 lanes";
    case kMuxUsb3Dp: return "USB3 + DP 2 lanes";
    case kMuxTunnel: return "tunnelling";
    default: return "unknown";
  }
}
// 0 normal, 1 reverse, -1 none (any other value)
inline int portOrientation(uint8_t o) { return o == 0 ? 0 : o == 1 ? 1 : -1; }

}  // namespace sm8750ucsi
