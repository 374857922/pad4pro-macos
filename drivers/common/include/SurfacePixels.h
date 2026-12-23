/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef SURFACE_PIXELS_H
#define SURFACE_PIXELS_H
#include <stdint.h>

/* Where the pixels of an IOSurface's plane lie, for everyone who touches them: the Metal driver in each process and the display.
 *
 * A plane of the compression type below ('&BGA', '&b38', ...) is laid out for Apple's GPU. Its creator only provides the room, IOSurface
 * gives clients no row length and no address for it, and what goes in there is decided here: Qualcomm's compression (UBWC 5.0) where the
 * GPU and the display both take it, else plain rows, 64 bytes aligned, from the plane's offset on.
 *
 * UBWC: a byte of flags for each block of 16 x 4 pixels, then the pixels in tiles, as Mesa lays them out (fdl6_layout_image,
 * DRM_FORMAT_MOD_QCOM_COMPRESSED) and the display controller reads them (Linux dpu_formats.c). The pixels are R, G, B, A in this order,
 * whatever the surface's format says: the display reads no other (mdp_format.c, ABGR8888 and ARGB8888). */
enum { SurfaceCompressionUniversal = 1 };               /* IOSurfaceGetCompressionTypeOfPlane, IOSurface::getCompressionTypeOfPlane */

struct SurfacePlane {                                   /* as IOSurface describes it */
    uint64_t offset, width, height, bytesPerRow;        /* the row length means nothing when the plane is compressed */
    uint32_t bytesPerElement, elementPixels;            /* an element of a compressed plane is a tile */
    uint32_t compressionType, planes;                   /* planes: of the surface */
    uint64_t surfaceBytes;                              /* the surface's whole allocation */
};
struct SurfacePixels {
    uint64_t offset, bytesPerRow;
    uint32_t bytesPerPixel;                             /* zero when a pixel is not whole bytes */
    uint32_t flagsBytesPerRow;                          /* zero: plain rows */
    uint64_t flagsBytes;                                /* the flags lie right before the pixels */
};

static constexpr uint64_t surfaceAlign(uint64_t value, uint64_t alignment) { return (value + alignment - 1) / alignment * alignment; }
static constexpr SurfacePixels surfacePixels(const SurfacePlane &plane)
{
    const uint32_t pixels = plane.elementPixels ? plane.elementPixels : 1;
    const uint32_t bytesPerPixel = plane.bytesPerElement % pixels ? 0 : plane.bytesPerElement / pixels;
    if (plane.compressionType != SurfaceCompressionUniversal) return {plane.offset, plane.bytesPerRow, bytesPerPixel, 0, 0};
    const uint64_t rowBytes = plane.width * bytesPerPixel;
    if (plane.planes == 1 && bytesPerPixel == 4 && plane.width >= 64 && plane.offset % 4096 == 0) {
        const uint64_t flagsRow = surfaceAlign(surfaceAlign(plane.width, 16) / 16, 64);
        const uint64_t flags = surfaceAlign(flagsRow * surfaceAlign(surfaceAlign(plane.height, 4) / 4, 16), 4096);
        const uint64_t row = surfaceAlign(rowBytes, 256), tiles = surfaceAlign(row * surfaceAlign(plane.height, 16), 4096);
        if (plane.offset + flags + tiles <= plane.surfaceBytes)
            return {plane.offset + flags, row, bytesPerPixel, static_cast<uint32_t>(flagsRow), flags};
    }
    return {plane.offset, surfaceAlign(rowBytes, 64), bytesPerPixel, 0, 0};
}
#endif
