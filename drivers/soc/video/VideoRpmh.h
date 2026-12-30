// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
// The rails (MXC, MMCX) and the video bus (BCM MM1) by RPMh, through the kernel's service.
// Portable (host tests in tests/bringup_host.cpp against a cmd-db image and a model of the votes).
//
// - cmd-db: the resources by name in a snapshot of the AOP command database (the layout of Linux drivers/soc/qcom/cmd-db.c as
//   Sm8750Gpu's Sm8750Rpmh.c and Sm8750Wifi's WifiSurvey.h read it: a 144-byte header with eight 16-byte slave records, 24-byte
//   entries, aux data from the data area): an ARC's level table (u16 vlvl per hlvl, zero padded) and a BCM's address.
// - corners: the first hlvl whose vlvl reaches the request (Linux rpmhpd_set_performance_state, Sm8750Gpu's Sm8750RpmhArcLevel).
// - the votes this driver holds: MXC at svs and MMCX at max(low_svs, the display's floor)
//   while the core is powered; MXC back to 0 at power-off, MMCX never below the floor (the boot framebuffer's display needs NOM_L1
//   and a DRV-2 vote replaces the DRV's earlier one); MM1 on while powered, off after. Only what changes is sent. These
//   needs go through the shared multimedia-vote helper (Sm8750MmVotes.h): the vote is the maximum of every
//   client's need (Sm8750Camera's level 3 is the other client) with the highest floor any client declares; alone, the same commands.
// The Hw adds to VideoOps.h's: bool rpmhWrite(const rpmh::Cmd *, unsigned) (one batch, waited on), and the shared votes' words:
// volatile uint32_t *mmWords(), volatile uint32_t *mmLock().
#pragma once
#include <stdint.h>
#include "Sm8750MmVotes.h"
#include "VideoOps.h"

namespace sm8750video {
namespace rpmh {

// --------------------------------------------------------------------------------------------------------------------- cmd-db
constexpr uint32_t kMagic = 0x0c0330db, kDataOffset = 144, kEntryBytes = 24, kSlaves = 8;
constexpr unsigned kSlaveArc = 3, kSlaveBcm = 5, kMaxLevels = 16;
enum : int { kFound = 0, kNotCmdDb = -1, kNotFound = -2, kCorrupt = -3 };

inline uint32_t le16(const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8; }
inline uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

struct Entry {
  uint32_t addr = 0, slave = 0, auxOffset = 0, auxLen = 0;
};
// A unique entry of that name (1..8 characters, zero padded) in a slave of that type: its address carries the type in 31:16.
inline int find(const uint8_t *db, uint32_t bytes, const char *name, unsigned slave, Entry *out)
{
  if (!db || bytes < kDataOffset || le32(db + 4) != kMagic) return kNotCmdDb;
  uint8_t key[8] = {};
  unsigned length = 0;
  while (length < 8 && name[length]) {
    key[length] = uint8_t(name[length]);
    ++length;
  }
  if (!length || name[length]) return kNotFound;
  unsigned matches = 0;
  Entry e;
  for (unsigned s = 0; s < kSlaves; ++s) {
    const uint8_t *h = db + 8 + 16 * s;
    const uint32_t id = le16(h), table = kDataOffset + le16(h + 2), data = kDataOffset + le16(h + 4), count = le16(h + 6);
    if (!id) break;
    if (table > bytes || count > (bytes - table) / kEntryBytes || data > bytes) return kCorrupt;
    for (uint32_t n = 0; n < count; ++n) {
      const uint8_t *p = db + table + kEntryBytes * n;
      bool same = true;
      for (unsigned i = 0; i < 8 && same; ++i) same = p[i] == key[i];
      if (!same) continue;
      ++matches;
      e.slave = id;
      e.addr = le32(p + 16);
      e.auxLen = le16(p + 20);
      e.auxOffset = data + le16(p + 22);
    }
  }
  if (!matches) return kNotFound;
  if (matches != 1 || e.slave != slave || (e.addr >> 16) != slave || (e.addr & 3) || e.auxOffset > bytes || e.auxLen > bytes - e.auxOffset)
    return kCorrupt;
  *out = e;
  return kFound;
}

struct Arc {
  uint32_t addr = 0;
  uint16_t vlvl[kMaxLevels] = {};
  unsigned count = 0;   // usable levels (up to the zero padding)
};
inline int arc(const uint8_t *db, uint32_t bytes, const char *name, Arc *a)
{
  Entry e;
  const int rc = find(db, bytes, name, kSlaveArc, &e);
  if (rc) return rc;
  const uint32_t entries = e.auxLen / 2;
  if (!entries || entries > kMaxLevels) return kCorrupt;
  Arc out;
  out.addr = e.addr;
  for (uint32_t i = 0; i < entries; ++i) out.vlvl[i] = uint16_t(le16(db + e.auxOffset + 2 * i));
  out.count = 1;
  while (out.count < entries && out.vlvl[out.count]) ++out.count;   // hlvl 0 may be 0 (off); later zeros are padding
  if (out.count < 2) return kCorrupt;                                 // a dummy ARC: nothing to vote
  *a = out;
  return kFound;
}
inline int bcm(const uint8_t *db, uint32_t bytes, const char *name, uint32_t *addr)
{
  Entry e;
  const int rc = find(db, bytes, name, kSlaveBcm, &e);
  if (rc) return rc;
  *addr = e.addr;
  return kFound;
}
// The first hlvl whose vlvl reaches the request; false when every level is lower.
inline bool level(const Arc &a, uint32_t vlvl, uint32_t *hlvl)
{
  for (uint32_t h = 0; h < a.count; ++h)
    if (a.vlvl[h] >= vlvl) {
      *hlvl = h;
      return true;
    }
  return false;
}

struct Cmd {
  uint32_t addr, data;
};

// -------------------------------------------------------------------------------------------------------- the video's votes
struct Resources {
  Arc mxc, mmcx;
  uint32_t mm1 = 0;
  int error = kNotCmdDb;
  const char *missing = nullptr;
};
inline Resources resources(const uint8_t *db, uint32_t bytes)
{
  Resources r;
  int rc = arc(db, bytes, kArcMxc, &r.mxc);
  if (rc) r.missing = kArcMxc;
  if (!rc && (rc = arc(db, bytes, kArcMmcx, &r.mmcx))) r.missing = kArcMmcx;
  if (!rc && (rc = bcm(db, bytes, kBcmMm1, &r.mm1))) r.missing = kBcmMm1;
  if (!rc && (r.mxc.addr == r.mmcx.addr || r.mm1 == r.mxc.addr || r.mm1 == r.mmcx.addr)) {
    rc = kCorrupt;
    r.missing = "distinct addresses";
  }
  r.error = rc;
  return r;
}

// The votes go through the shared multimedia-vote helper (Sm8750MmVotes.h, Sm8750Gpu's words): the video core is
// one client; Sm8750Camera's level 3 is another; the display's floor is the highest MMCX floor any client declares. With Sm8750Video
// alone the commands are exactly those this file sent before the helper (railsUp: MXC svs and MMCX max(low_svs, floor) in one batch,
// only what changes; railsDown: MXC 0, MMCX to the floor, only what changes and only for what was sent; bus: MM1 on/off when it
// changes); with another client the maximum of the needs is voted, so the video core's release never drops the camera's need.
// The Hw adds: volatile uint32_t *mmWords() (sm8750_mm_votes), volatile uint32_t *mmLock() (sm8750_mm_votes_owner).
struct Votes {
  uint32_t floorVlvl = kMmcxDisplayFloor;   // MMCX is never voted or lowered below this
  bool mm1On = false;                       // the video core's own MM1 need
  uint32_t requests = 0, unchanged = 0;
  Sm8750MmVotes mm{};                        // this client's view of the shared votes (its counters persist)
};
static_assert(kLockTag == Sm8750MmTagVideo, "the shared votes' video tag");
static_assert(kBcmMm1On == SM8750_MM_BCM_ON && kBcmMm1Off == SM8750_MM_BCM_OFF, "MM1's command words");

template <class O>
struct MmContext {
  O *ops;
  const Resources *res;
  Votes *v;
  static uint32_t address(void *c, unsigned r)
  {
    const Resources &x = *static_cast<MmContext *>(c)->res;
    return r == SM8750_MM_MXC ? x.mxc.addr : r == SM8750_MM_MMCX ? x.mmcx.addr : r == SM8750_MM_MM1 ? x.mm1 : 0;
  }
  static int arcLevel(void *c, unsigned r, uint32_t vlvl, uint32_t *hlvl)
  {
    const Resources &x = *static_cast<MmContext *>(c)->res;
    if (r != SM8750_MM_MXC && r != SM8750_MM_MMCX) return -3;
    return level(r == SM8750_MM_MXC ? x.mxc : x.mmcx, vlvl, hlvl) ? 0 : -3;
  }
  static int sendCmds(void *c, const Sm8750MmCmd *cmds, unsigned n)
  {
    MmContext &k = *static_cast<MmContext *>(c);
    Cmd out[SM8750_MM_RESOURCES];
    for (unsigned i = 0; i < n && i < SM8750_MM_RESOURCES; ++i) out[i] = {cmds[i].addr, cmds[i].data};
    ++k.v->requests;
    return k.ops->hw.rpmhWrite(out, n) ? 0 : -1;
  }
  static void sleepMs(void *c, uint32_t ms) { static_cast<MmContext *>(c)->ops->hw.sleepMs(ms); }
  static void report(void *c, uint32_t event, uint32_t a, uint32_t b)
  {
    if (event == Sm8750MmLockWaiting || event == Sm8750MmLockBusy || event == Sm8750MmLockLost)
      static_cast<MmContext *>(c)->ops->hw.note("rpmh: the shared multimedia-vote lock %s %#x%s", event == Sm8750MmLockWaiting ? "is held by"
                                                : event == Sm8750MmLockBusy ? "stayed held by" : "was lost to", a,
                                                event == Sm8750MmLockBusy ? ": nothing voted" : "");
    (void)b;
  }
};
// One update of the video client's needs (mask: the resources it changes). 0 or kErrRpmh.
template <class O>
int mmUpdate(O &ops, const Resources &res, Votes &v, uint32_t mask, const uint32_t need[SM8750_MM_RESOURCES])
{
  MmContext<O> ctx{&ops, &res, &v};
  const Sm8750MmVotesOps mmOps = {&ctx, MmContext<O>::address, MmContext<O>::arcLevel, MmContext<O>::sendCmds, MmContext<O>::sleepMs,
                                 MmContext<O>::report};
  v.mm.words = ops.hw.mmWords();
  v.mm.lock = ops.hw.mmLock();
  v.mm.tag = Sm8750MmTagVideo;
  v.mm.client = SM8750_MM_VIDEO;
  v.mm.floor[SM8750_MM_MMCX] = v.floorVlvl;
  v.mm.ops = &mmOps;
  const int rc = sm8750_mm_votes_update(&v.mm, mask, need);
  v.mm.ops = nullptr;
  if (!rc && !v.mm.count) ++v.unchanged;
  return rc ? kErrRpmh : kOk;
}

// The rails for a powered core: MXC to mxcVlvl, MMCX to max(mmcxVlvl, floor), in one batch, only what changes. 0 or kErrRpmh.
template <class O>
int railsLevel(O &ops, const Resources &res, Votes &v, uint32_t mxcVlvl, uint32_t mmcxVlvl)
{
  if (res.error) return kErrRpmh;
  const uint32_t need[SM8750_MM_RESOURCES] = {mxcVlvl, mmcxVlvl, 0};
  const int rc = mmUpdate(ops, res, v, 1u << SM8750_MM_MXC | 1u << SM8750_MM_MMCX, need);
  const Sm8750MmVotes &m = v.mm;
  if (rc)
    ops.hw.note("rpmh: rails opp: mxc.lvl hlvl %u (vlvl %#x), mmcx.lvl hlvl %u (vlvl %#x, floor %#x; others mxc %#x mmcx %#x): %u "
                "command(s) FAILED",
                m.level[SM8750_MM_MXC], m.vote[SM8750_MM_MXC], m.level[SM8750_MM_MMCX], m.vote[SM8750_MM_MMCX], v.floorVlvl,
                m.others[SM8750_MM_MXC], m.others[SM8750_MM_MMCX], m.count);
  return rc;
}
// The rails for a powered core: MXC to svs, MMCX to max(low_svs, floor), in one batch, only what changes. 0 or kErrRpmh.
template <class O>
int railsUp(O &ops, const Resources &res, Votes &v)
{
  if (res.error) return kErrRpmh;
  const uint32_t need[SM8750_MM_RESOURCES] = {kMxcNeed, kMmcxNeed, 0};
  const int rc = mmUpdate(ops, res, v, 1u << SM8750_MM_MXC | 1u << SM8750_MM_MMCX, need);
  const Sm8750MmVotes &m = v.mm;
  if (rc)
    ops.hw.note("rpmh: rails up: mxc.lvl hlvl %u (vlvl %#x), mmcx.lvl hlvl %u (vlvl %#x, floor %#x; others mxc %#x mmcx %#x): %u "
                "command(s) FAILED",
                m.level[SM8750_MM_MXC], m.vote[SM8750_MM_MXC], m.level[SM8750_MM_MMCX], m.vote[SM8750_MM_MMCX], v.floorVlvl,
                m.others[SM8750_MM_MXC], m.others[SM8750_MM_MMCX], m.count);
  return rc;
}
// After the power-off: MXC to hlvl 0, MMCX to the floor (nothing when it already is there: the usual case). Only what changes; with
// another client's need (the camera's), its level instead.
template <class O>
int railsDown(O &ops, const Resources &res, Votes &v)
{
  if (res.error) return kErrRpmh;
  const uint32_t need[SM8750_MM_RESOURCES] = {0, 0, 0};
  const int rc = mmUpdate(ops, res, v, 1u << SM8750_MM_MXC | 1u << SM8750_MM_MMCX, need);
  const Sm8750MmVotes &m = v.mm;
  if (rc)
    ops.hw.note("rpmh: rails down: mxc.lvl hlvl %u (others %#x), mmcx.lvl hlvl %u (vlvl %#x): %u command(s) FAILED",
                m.level[SM8750_MM_MXC], m.others[SM8750_MM_MXC], m.level[SM8750_MM_MMCX], m.vote[SM8750_MM_MMCX], m.count);
  return rc;
}
// BCM MM1 on (x 0, y 1, commit) or off (commit, valid 0); waited on. Off is sent only when no other client needs it.
template <class O>
int bus(O &ops, const Resources &res, Votes &v, bool on)
{
  if (res.error) return kErrRpmh;
  const uint32_t need[SM8750_MM_RESOURCES] = {0, 0, on ? kBcmMm1On : 0u};
  const int rc = mmUpdate(ops, res, v, 1u << SM8750_MM_MM1, need);
  const Sm8750MmVotes &m = v.mm;
  if (rc)
    ops.hw.note("rpmh: MM1 %s (%08x) FAILED", on ? "on" : "off", m.level[SM8750_MM_MM1]);
  else if (!on && m.others[SM8750_MM_MM1])
    ops.hw.note("rpmh: MM1 stays on (another client needs it)");
  if (!rc) v.mm1On = on;
  return rc;
}

}  // namespace rpmh
}  // namespace sm8750video
