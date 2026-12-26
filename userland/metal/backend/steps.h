// SPDX-License-Identifier: BSD-2-Clause-Patent
// The backend's own compute functions, which run between a client's commands. Each works on a grid of threads by a record in memory.
#pragma once
#include <stdint.h>

namespace adreno {

enum class Step : uint8_t {
    Decode,                                            // fills the texture of CodedRows from their codes, a thread per texel
    Encode,                                            // stores its colours there as codes
    Copy,                                              // CopiedRows, a thread per word
    Nanoseconds,                                       // CopiedRows of timestamps, a thread for each: see nanoseconds()
    Count
};

// The rows of a surface that hold colours of an extended range as codes, and a texture of the colours themselves to draw to in their place:
// blending codes would blend the 384 that black is, too.
struct CodedRows {
    uint64_t colors, alpha;                            // addresses of the first texels; alpha is a byte each in a plane of its own, or none
    uint32_t bytesPerRow, alphaBytesPerRow;
    uint32_t words;                                    // blue, green, red and alpha in the high bits of 16 each, not packed in 32
    uint32_t srgb;                                     // the codes are of colours encoded with sRGB's curve, see shader::TextureCodes
    uint32_t texture;                                  // its slot, with one level to write
};
// Rows of words to copy to other rows.
struct CopiedRows {
    uint64_t from, to;                                 // addresses of the first words
    uint32_t bytesPerRowFrom, bytesPerRowTo;           // zero to copy one row over and over
};

constexpr uint32_t stepThreads = 8;                    // in a row and in a column of a threadgroup
constexpr uint32_t mostStepThreads = 65535 * stepThreads;              // in a row and in a column of the grid: Turnip's max_workgroup_count

}  // namespace adreno
