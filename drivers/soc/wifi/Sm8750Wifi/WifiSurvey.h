// SPDX-License-Identifier: BSD-2-Clause-Patent
// What the power-up needs to know of this tablet before its first write: which PMIC peripherals the supplies' regulators are (read
// over the SPMI arbiter's observer channel) and the supplies' RPMh addresses (the AOP command database). Portable (host tests in
// tests/wifi_host.cpp).
#pragma once
#include <stdint.h>
#include "WifiHw.h"
#include "Sm8750SpmiObserver.h"

namespace sm8750wifi {
using namespace sm8750spmi;

// ---------------------------------------------------------------------------------------------------------------- decoders
inline bool gdscOn(uint32_t gdscr) { return (gdscr & kGdscPwrOn) != 0; }
inline bool branchOff(uint32_t cbcr) { return (cbcr & kCbcrClkOff) != 0; }
inline bool resetAsserted(uint32_t bcr) { return (bcr & kBcrAssert) != 0; }

// The DesignWare LTSSM state (PORT_DEBUG0 bits 5:0); only the states a first link test needs by name.
inline const char *ltssmName(uint32_t state)
{
  switch (state & kLtssmMask) {
  case 0x00: return "detect.quiet";
  case 0x01: return "detect.active";
  case 0x02: return "polling.active";
  case 0x11: return "L0";
  default: return "other";
  }
}

// ------------------------------------------------------------------------------------- the supplies' regulators over SPMI, read only
// The kinds behind the rails, TYPE and SUBTYPE: the PM8550VE's FTSMPS525 and its NLDO515, whose set points are little-endian mV.
constexpr uint8_t kSmpsIdentity[2] = {0x1c, 0x11}, kLdoIdentity[2] = {0x04, 0xad};

// The peripheral behind `apid` is the rail's regulator, and the registers level 2 reads of it answer. The identity decides whose
// registers those are, and while other drivers use the arbiter one read of it can come back "ok" with another register's value:
// two reads in a row have to agree.
inline bool isRegulator(const Io &io, int apid, const Rail &rail)
{
  const uint8_t(&kind)[2] = rail.smps ? kSmpsIdentity : kLdoIdentity;
  uint8_t first[2], second[2], status, regs[7];
  return spmiRead(io, apid, 0x04, first, 2) == ReadResult::ok && spmiRead(io, apid, 0x04, second, 2) == ReadResult::ok &&
         first[0] == second[0] && first[1] == second[1] && first[0] == kind[0] && first[1] == kind[1] &&
         spmiRead(io, apid, 0x08, &status, 1) == ReadResult::ok && spmiRead(io, apid, 0x40, regs, sizeof regs) == ReadResult::ok;
}

// The PPID and the APID of every rail's regulator that is not known yet (PPID 0). Returns how many the arbiter maps that did not
// answer as their rail's kind: worth asking again. A rail the arbiter does not map stays at 0.
inline unsigned findRegulators(const Io &io, uint16_t (&ppid)[kRailCount], int (&apid)[kRailCount])
{
  const Arbiter arbiter = spmiArbiter(io);
  if (!arbiter.v7) return 0;
  unsigned silent = 0;
  for (unsigned i = 0; i < kRailCount; ++i) {
    if (ppid[i]) continue;
    const Rail &rail = kRails[i];
    const uint16_t at = uint16_t(rail.sid << 8 | (rail.smps ? smpsPage(rail.smps) : ldoPage(rail.ldo)));
    const int found = spmiFindApid(io, arbiter, at).apid;
    if (found < 0) continue;
    if (!isRegulator(io, found, rail)) {
      ++silent;
      continue;
    }
    ppid[i] = at;
    apid[i] = found;
  }
  return silent;
}

// ------------------------------------------------------------------------------------------- the AOP command database, read only
// The address of an RPMh resource by name.
// Header: u32 version, u32 magic, 8 slave records of 16 bytes (u16 id, header offset, data offset, entry count, ...), u32 checksum,
// u32 reserved, then the data area the offsets count from (byte 144). Entries are 24 bytes: an 8-byte id, two u32 priorities, u32
// address, u16 aux length, u16 aux offset. Returns 0 with the address, -1 not a cmd-db, -2 no such resource, -3 corrupt.
constexpr uint32_t kCmdDbMagic = 0x0c0330db;
// An entry's aux data sits at the data area + the slave's data offset (its record's +4) + the entry's aux offset; `aux`/`auxBytes`
// get where and how long (0 when it has none or it would lie outside the copy).
inline int cmdDbEntry(const uint8_t *db, uint64_t bytes, const char *name, uint32_t *address, uint64_t *aux, uint32_t *auxBytes)
{
  auto u16 = [db](uint64_t at) { return uint32_t(db[at] | db[at + 1] << 8); };
  auto u32 = [&u16](uint64_t at) { return u16(at) | u16(at + 2) << 16; };
  if (aux) *aux = 0;
  if (auxBytes) *auxBytes = 0;
  if (bytes < 144 || u32(4) != kCmdDbMagic) return -1;
  char id[8] = {0};
  for (unsigned i = 0; i < 8 && name[i]; ++i) id[i] = name[i];
  for (unsigned sl = 0; sl < 8; ++sl) {
    const uint64_t slave = 8 + 16 * sl;
    if (!u16(slave)) break;
    const uint64_t heads = 144 + u16(slave + 2), count = u16(slave + 6);
    if (heads > bytes || count * 24 > bytes - heads) return -3;
    for (uint64_t e = 0; e < count; ++e) {
      const uint64_t entry = heads + 24 * e;
      bool same = true;
      for (unsigned i = 0; i < 8 && same; ++i) same = db[entry + i] == uint8_t(id[i]);
      if (!same) continue;
      *address = u32(entry + 16);
      const uint32_t length = u16(entry + 20);
      const uint64_t at = 144 + uint64_t(u16(slave + 4)) + u16(entry + 22);
      if (length && at < bytes && length <= bytes - at) {
        if (aux) *aux = at;
        if (auxBytes) *auxBytes = length;
      }
      return *address ? 0 : -3;
    }
  }
  return -2;
}
inline int cmdDbFind(const uint8_t *db, uint64_t bytes, const char *name, uint32_t *address)
{
  return cmdDbEntry(db, bytes, name, address, nullptr, nullptr);
}

// A bus clock manager's aux data (cmd-db): u32 unit, u16 width, u8 clock domain. 0 with the three, -4 when the entry has fewer than
// the 7 bytes that carry them.
struct BcmAux { uint32_t unit = 0; uint16_t width = 0; uint8_t domain = 0; };
inline int cmdDbBcm(const uint8_t *db, uint64_t bytes, const char *name, uint32_t *address, BcmAux &out)
{
  uint64_t aux = 0;
  uint32_t length = 0;
  renew(out);
  const int rc = cmdDbEntry(db, bytes, name, address, &aux, &length);
  if (rc) return rc;
  if (length < 7) return -4;
  out.unit = uint32_t(db[aux]) | uint32_t(db[aux + 1]) << 8 | uint32_t(db[aux + 2]) << 16 | uint32_t(db[aux + 3]) << 24;
  out.width = uint16_t(db[aux + 4] | db[aux + 5] << 8);
  out.domain = db[aux + 6];
  return 0;
}

}  // namespace sm8750wifi
