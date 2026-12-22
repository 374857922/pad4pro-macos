// SPDX-License-Identifier: BSD-2-Clause-Patent
// Metal's pixel and vertex formats as this GPU holds them.
#pragma once
#import "MetalSPI.h"
#include "../shader_abi.h"

namespace format {

// The formats Metal's public header does not name.
constexpr MTLPixelFormat YCBCR8_420_2P = MTLPixelFormat(500), YCBCR8_422_2P = MTLPixelFormat(502), YCBCR8_444_2P = MTLPixelFormat(503),
                         YCBCR10_420_2P = MTLPixelFormat(505), YCBCR10_422_2P = MTLPixelFormat(506), YCBCR10_444_2P = MTLPixelFormat(507),
                         RGB8_420_2P = MTLPixelFormat(540), RGB8_422_2P = MTLPixelFormat(541), RGB8_444_2P = MTLPixelFormat(542),
                         RGB10_420_2P = MTLPixelFormat(543), RGB10_422_2P = MTLPixelFormat(544), RGB10_444_2P = MTLPixelFormat(545);

enum class Values : uint8_t { Float, Unsigned, Signed };

struct Info {
    VkFormat format;                                   // VK_FORMAT_UNDEFINED: this GPU has no form of it
    uint8_t blockBytes, blockWidth, blockHeight;
    Values values;
    VkImageAspectFlags aspects;
};
const Info &info(MTLPixelFormat);
MTLPixelFormat twin(MTLPixelFormat);                   // the same texels with the other transfer function, linear or sRGB; or itself

// A video frame's planes, or none for a format that is not one.
struct Video {
    VkFormat luma;
    uint8_t bits, chromaX, chromaY;                    // luma texels per chroma texel
    bool converted;                                    // to red, green and blue; else read as codes
};
const Video *video(MTLPixelFormat);

enum class YCbCrMatrix : uint8_t { BT601, BT709, BT2020, Codes };
shader::TextureCodes videoCodes(const Video &, YCbCrMatrix, bool fullRange);
shader::TextureCodes extendedRangeCodes();             // of BGR10_XR

VkFormatFeatureFlags2 features(VkPhysicalDevice, VkFormat);

VkFormat vertex(MTLVertexFormat);                      // VK_FORMAT_UNDEFINED: this GPU cannot fetch it

}  // namespace format
