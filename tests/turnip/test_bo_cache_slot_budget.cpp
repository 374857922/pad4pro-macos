// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test for Turnip's darwin_cache_default_mb(): what each kind of client the kernel describes (NativeAdrenoABI.h) keeps cached.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include "NativeAdrenoABI.h"

#define TU_DARWIN_SURFACE_BYTES (3392ull * 2400 * 4)

struct {
    NativeAdrenoAbiDeviceInfo info;
} dw;

#include "bo_cache_default.inc"

static void check_client(uint64_t va_size, uint32_t role, uint64_t want_large_mb, uint64_t want_small_mb)
{
    dw.info = {};
    dw.info.va_size = va_size;
    dw.info.flags = NativeAdrenoDeviceClientIova | role;
    assert(darwin_cache_default_mb(false) == want_large_mb);
    assert(darwin_cache_default_mb(true) == want_small_mb);
}

int main()
{
    // 3392 * 2400 * 4 = 32,563,200 B -> ceil_div(1 MiB) = 32 MiB.
    // Total budgets (large + small): render 192+16=208 MiB; every other client 16+8=24 MiB.
    constexpr uint64_t surface_mb = (TU_DARWIN_SURFACE_BYTES + (1u << 20) - 1) >> 20;
    static_assert(surface_mb == 32);
    constexpr uint64_t kRenderLarge = 6 * surface_mb, kRenderSmall = 16, kClientLarge = 16, kClientSmall = 8;

    check_client(0, 0, kRenderLarge, kRenderSmall);   // VM / virtio-gpu: no window, no role
    check_client(UINT64_C(31) << 30, NativeAdrenoDeviceRenderServer, kRenderLarge, kRenderSmall);
    check_client(UINT64_C(5632) << 20, NativeAdrenoDeviceRenderServer, kRenderLarge, kRenderSmall);   // in an ordinary window
    check_client(UINT64_C(5632) << 20, 0, kClientLarge, kClientSmall);

    std::printf("PASS turnip BO cache role budgets\n");
    return 0;
}
