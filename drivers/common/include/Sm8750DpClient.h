// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sm8750Dp's display, header only: no link dependency. The display driver finds the service by its class name and calls
//   service->callPlatformFunction("Sm8750DpDisplay", false, request, nullptr, nullptr, nullptr)
// Nothing of DisplayPort is powered before a client attached. Its two calls come from Sm8750Dp's thread with no lock held; the
// stream stops once `unplugged` returned. What the client asks for returns at once.
#ifndef SM8750_DP_CLIENT_H
#define SM8750_DP_CLIENT_H
#include <Sm8750DpuOutput.h>
#ifdef KERNEL
#include <pexpert/pexpert.h>
#endif

#define kSm8750DpClass "Sm8750Dp"
#define kSm8750DpDisplayFunction "Sm8750DpDisplay"
#define kSm8750DpDisplayVersion 1u

// Boot argument sm8750-dp. The two tests run the whole path with no display: an open link, and a display made up for the client.
enum Sm8750DpMode : uint32_t { kSm8750DpOff = 0, kSm8750DpHotplug, kSm8750DpTest1440p60, kSm8750DpTest2160p60, kSm8750DpModes };
#ifdef KERNEL
inline Sm8750DpMode sm8750DpMode()
{
  uint32_t mode = kSm8750DpOff;
  PE_parse_boot_argn("sm8750-dp", &mode, sizeof mode);
  return mode < kSm8750DpModes ? Sm8750DpMode(mode) : kSm8750DpOff;
}
#endif

struct Sm8750DpDisplay {
  static constexpr unsigned kModes = 16;
  struct Mode {
    Sm8750DpuTiming timing;
    uint32_t id, refresh;   // refresh: 16.16 Hz
    constexpr bool operator==(const Mode &) const = default;
  };
  char vendor[4] = {}, name[14] = {};   // EDID's, NUL terminated
  uint16_t product = 0, year = 0;
  uint32_t serial = 0;
  uint8_t week = 0;
  uint16_t widthMm = 0, heightMm = 0;   // zero when the display has none to tell
  uint32_t count = 0, current = 0;
  Mode modes[kModes] = {};   // the preferred one first
  constexpr bool operator==(const Sm8750DpDisplay &) const = default;
};

struct Sm8750DpClient {
  // The stream started in modes[current] and is black until a flip. Without an `unplugged` since the last call it is the same display,
  // back from its sleep, a new training or another mode.
  void (*plugged)(void *context, const Sm8750DpDisplay *display);
  void (*unplugged)(void *context);
};

enum Sm8750DpDisplayOp : uint32_t {
  kSm8750DpAttach = 0,   // for good; a display already there is reported again
  kSm8750DpSelect,       // timing: one of the display's modes
  kSm8750DpPower,        // on: false while the display sleeps. Every plug starts awake
};
struct Sm8750DpDisplayRequest {
  uint32_t size, version, op;
  bool on;
  Sm8750DpuTiming timing;
  const Sm8750DpClient *client;
  void *context;
};

#endif
