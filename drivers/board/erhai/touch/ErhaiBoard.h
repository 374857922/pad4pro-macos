// SPDX-License-Identifier: BSD-2-Clause-Patent
// sm8750-erhai.dts and drivers/input/touchscreen/nt36536 at linux-sm8750
// 658c139dd9f3f51acd019545febb65f7a7956be2. GPIO SPI uses the SE4 pins in mode 0.
#pragma once
#include <stdint.h>
namespace erhai {
constexpr unsigned miso = 48, mosi = 49, clk = 50, cs = 51, irq = 162;
constexpr unsigned panelReset = 98, spiMaxHz = 12000000;
constexpr int width = 2400, height = 3392;
}
