// SPDX-License-Identifier: BSD-2-Clause-Patent
// What compiled shaders and the code that runs them agree on. The compiler plug-in and the driver build this one file, and its
// digest is part of Metal's cache identity, so a change here empties every shader cache.
#pragma once
#include <bit>
#include <stdint.h>
#include <type_traits>
#include <vulkan/vulkan_core.h>

namespace shader {

enum class Stage : uint8_t { Vertex, Fragment, Compute };

struct Tessellation {
    uint8_t vertices;              // of the domain: 3 triangle, 4 quad, 0 no tessellation
    uint8_t partition;             // MTLTessellationPartitionMode
    uint8_t clockwise;
    uint8_t controlPoints;
};

// Everything outside the function itself that its machine code depends on.
struct CompileKey {
    Stage stage;
    uint8_t samples;               // fragment: the raster sample count
    uint8_t amplification;         // vertex, fragment: the most views one vertex may go to
    uint8_t zero;
    Tessellation tessellation;     // vertex
    uint16_t threads[3];           // compute: the threadgroup size the pipeline requires, or zero
    uint16_t zeroes;
};
static_assert(std::has_unique_object_representations_v<CompileKey>);

// The arguments of a stage, as the shader finds them: a record whose address is the stage's push constant. Bit n of a mask is the
// Metal index n. The record holds, for used indices only and in this order, a GPU address per buffer (uint64_t), then a heap slot
// per texture and per sampler and a byte offset per threadgroup buffer (uint32_t each), then the grid.
struct Arguments {
    uint32_t buffers, writtenBuffers;
    uint64_t textures[2], writtenTextures[2];
    uint32_t samplers;             // bits 0-15 the API's, bits 16-31 the function's own constant samplers
    uint32_t threadgroupBuffers;
    uint32_t readsGrid;            // three uint32_t: threads per grid
    uint32_t zero;

    constexpr uint32_t bufferOffset(unsigned n) const { return 8 * below(buffers, n); }
    constexpr uint32_t textureOffset(unsigned n) const {
        return 8 * std::popcount(buffers) + 4 * (n < 64 ? below(textures[0], n) : std::popcount(textures[0]) + below(textures[1], n - 64));
    }
    constexpr uint32_t samplerOffset(unsigned n) const { return textureOffset(128) + 4 * below(samplers, n); }
    constexpr uint32_t threadgroupOffset(unsigned n) const { return samplerOffset(32) + 4 * below(threadgroupBuffers, n); }
    constexpr uint32_t gridOffset() const { return threadgroupOffset(32); }
    constexpr uint32_t bytes() const { return gridOffset() + (readsGrid ? 12 : 0); }

private:
    static constexpr int below(uint64_t mask, unsigned n) { return std::popcount(n < 64 ? mask & ((uint64_t(1) << n) - 1) : mask); }
};

// Push constants: one record address per stage, so a graphics pipeline's stages never share one.
constexpr uint32_t pushConstantBytes = 16;
constexpr uint32_t recordAddressOffset(Stage stage) { return stage == Stage::Fragment ? 8 : 0; }

// One heap of 64-byte descriptors holds every texture and sampler of the process; MTLResourceID is the slot. A texture takes two
// slots: the first to sample or read, the second to write.
constexpr uint32_t heapSlotBytes = 64;
constexpr uint32_t writableSlot(uint32_t texture) { return texture + 1; }

// A sampler from either source, MTLSamplerDescriptor or a constexpr in the shader.
struct SamplerState {
    uint8_t minFilter, magFilter;                      // VkFilter
    uint8_t mipmapMode;                                // VkSamplerMipmapMode
    uint8_t addressU, addressV, addressW;              // VkSamplerAddressMode
    uint8_t borderColor;                               // VkBorderColor
    uint8_t compareOp;                                 // VkCompareOp; VK_COMPARE_OP_NEVER compares nothing
    uint8_t maxAnisotropy;
    uint8_t unnormalized;
    uint8_t reduction;                                 // VkSamplerReductionMode
    uint8_t mipmapped;                                 // zero: only the first level
    float lodMin, lodMax, lodBias;
    bool operator==(const SamplerState &) const = default;
};

// What the compiler returns for a function: this, then the code of each hardware stage in turn.
struct CompiledStage {
    Arguments arguments;
    uint32_t constantSamplers;
    SamplerState constantSampler[16];
    uint32_t threadgroupBytes;                         // compute: threadgroup memory the function itself declares
    uint16_t threads[3];                               // compute: the size the function or the key requires, or zero
    uint16_t threadExecutionWidth, maxTotalThreads;
    uint8_t readsAttachments;                          // fragment: colour attachments it reads
    uint8_t writesAttachments;
    uint32_t vertexAttributes;                         // vertex: attribute indices it fetches
    uint32_t codeBytes[3];                             // vertex, then tessellation control and evaluation; or the one stage
};

}  // namespace shader
