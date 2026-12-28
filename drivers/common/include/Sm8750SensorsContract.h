// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// A file of this unit's sensor pack (SensorsPack.h), for the drivers whose calibration Android keeps beside the sensors'. False while
// the pack is not read, or without the file. The bytes stay for the boot.
extern "C" bool sm8750_sensors_file(const char *path, const uint8_t **bytes, uint32_t *size);
