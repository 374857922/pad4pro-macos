// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#import "Barriers.h"

#include <memory>

NS_ASSUME_NONNULL_BEGIN

@class AdrenoBuffer;

// What a client asked for, or what a view shows.
struct TextureShape {
    MTLTextureType type;
    MTLPixelFormat pixelFormat;
    NSUInteger width, height, depth, levels, samples, layers;
    MTLTextureUsage usage;
    MTLTextureSwizzleChannels swizzle;
    BOOL optimizedContents;

    bool isCube() const { return type == MTLTextureTypeCube || type == MTLTextureTypeCubeArray; }
    NSUInteger faces() const { return isCube() ? 6 : 1; }
    NSUInteger slices() const { return layers * faces(); }
    MTLSize sizeOfLevel(NSUInteger level) const;
};
TextureShape shapeOf(MTLTextureDescriptor *);

// Rows the GPU can read and write where they are hold whole tiles of 16 texels, fd6_layout.c.
NSUInteger linearRowAlignment(const adreno::Device *, NSUInteger texelBytes);

@interface AdrenoTexture : AdrenoResource <MTLTextureSPI> {
@public
    VkImage _image;                                    // null for a texture buffer
    uint32_t _slot;                                    // in the heap, zero for a texture no shader may use
    std::unique_ptr<shader::TextureCodes> _codes;      // null for a texture that holds colours
    TextureShape _shape;
    VkFormat _format;
    VkFormatFeatureFlags2 _features;
    VkImageAspectFlags _aspects;
    NSUInteger _firstLevel, _firstSlice;               // in the image
    char *_Nullable _rows;                             // the texels, where the CPU has them in rows of _bytesPerRow
    NSUInteger _bytesPerRow;
    bool _hostTransfer;                                // the CPU can reach the texels of _image
    bool _copied;                                      // it or its chroma is a copy, see refreshIn:after:
    AdrenoTexture *_Nullable _chroma;                  // a video frame's second plane
}
- (nullable instancetype)initWithDevice:(AdrenoDevice *)device descriptor:(MTLTextureDescriptor *)descriptor;
- (nullable instancetype)initWithBuffer:(AdrenoBuffer *)buffer
                             descriptor:(MTLTextureDescriptor *)descriptor
                                 offset:(NSUInteger)offset
                            bytesPerRow:(NSUInteger)bytesPerRow;
- (nullable instancetype)initWithSurface:(AdrenoMemory *)surface plane:(NSUInteger)plane descriptor:(MTLTextureDescriptor *)descriptor;

// A texture that gets its place in a heap from bindAtOffset:.
- (nullable instancetype)initInHeapOf:(AdrenoDevice *)device memory:(nullable AdrenoMemory *)memory descriptor:(MTLTextureDescriptor *)descriptor;
- (bool)bindAtOffset:(NSUInteger)offset;
@property (nonatomic, readonly) MTLSizeAndAlign imageSize;
+ (MTLSizeAndAlign)imageSizeOf:(MTLTextureDescriptor *)descriptor device:(AdrenoDevice *)device;

- (VkImageView)attachmentViewOfLevel:(NSUInteger)level slice:(NSUInteger)slice layers:(NSUInteger)layers;
- (VkImageSubresourceLayers)layersOfLevel:(NSUInteger)level slice:(NSUInteger)slice count:(NSUInteger)count;

// A texture over rows that the GPU cannot read where they are is a copy, brought up to date in scopes of its own by each encoder that
// reads it.
- (void)refreshIn:(VkCommandBuffer)commands after:(Hazards &)hazards;
@end

@interface AdrenoTexture (Bytes)
// Moves REGION between the texture and CPU memory with rows of BYTESPERROW.
- (void)copy:(char *)bytes
        bytesPerRow:(NSUInteger)bytesPerRow
      bytesPerImage:(NSUInteger)bytesPerImage
             region:(MTLRegion)region
              level:(NSUInteger)level
              slice:(NSUInteger)slice
          toTexture:(bool)toTexture;
@end

NS_ASSUME_NONNULL_END
