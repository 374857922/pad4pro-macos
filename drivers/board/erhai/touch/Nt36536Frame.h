// SPDX-License-Identifier: BSD-2-Clause-Patent
// What the NT36536 says about its own firmware (drivers/input/touchscreen/nt36536, linux-sm8750
// 658c139dd9f3f51acd019545febb65f7a7956be2).
#pragma once
#include <stdint.h>

namespace erhaitouch {

// nt36536.h RST_COMPLETE_STATE (0xA0..0xAF).
static constexpr uint8_t kResetStateInit = 0xa0;
static constexpr uint8_t kResetStateMax = 0xaf;
// nt36536.c nvt_fw_recovery (six 0x77 bytes).
static constexpr uint8_t kRecoveryByte = 0x77;
static constexpr unsigned kRecoveryBytes = 6;

constexpr bool isRecoveryFrame(const uint8_t *bytes, unsigned len)
{
    if (!bytes || len < kRecoveryBytes) return false;
    for (unsigned i = 0; i < kRecoveryBytes; ++i)
        if (bytes[i] != kRecoveryByte) return false;
    return true;
}

// Verifies NT36536 boot signature: EVENT_MAP_RESET_COMPLETE (0x130960) in 0xA0..0xAF,
// EVENT_MAP_FWINFO (0x130978) complement fwVer + fwVerBar == 0xFF (and matching the
// loaded image version when known), and optional report header free of 0x77 recovery bytes.
constexpr bool bootSignatureOk(uint8_t resetState, uint8_t fwVer, uint8_t fwVerBar,
                               const uint8_t *head6 = nullptr, uint8_t expectedFwVer = 0)
{
    if (resetState < kResetStateInit || resetState > kResetStateMax) return false;
    if (!fwVer || fwVer == 0xffu || unsigned(fwVer) + unsigned(fwVerBar) != 255u) return false;
    if (expectedFwVer && fwVer != expectedFwVer) return false;
    if (head6 && isRecoveryFrame(head6, kRecoveryBytes)) return false;
    return true;
}

}  // namespace erhaitouch
