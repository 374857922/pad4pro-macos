/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef SURFACE_PIXELS_H
#define SURFACE_PIXELS_H
#include <stdint.h>

/* Where the pixels of an IOSurface's plane lie, for everyone who touches them: the Metal driver in each process and the display.
 *
 * A plane of the compression type below ('&BGA', '&b38', ...) is laid out for Apple's GPU. Its creator only provides the room, IOSurface
 * gives clients no row length and no address for it, and what goes in there is decided here: plain rows, 64 bytes aligned, from the
 * plane's offset on. */
enum { SurfaceCompressionUniversal = 1 };               /* IOSurfaceGetCompressionTypeOfPlane, IOSurface::getCompressionTypeOfPlane */

struct SurfacePlane {                                   /* as IOSurface describes it */
    uint64_t offset, width, bytesPerRow;                /* the row length means nothing when the plane is compressed */
    uint32_t bytesPerElement, elementPixels;            /* an element of a compressed plane is a tile */
    uint32_t compressionType;
};
struct SurfacePixels {
    uint64_t offset, bytesPerRow;
    uint32_t bytesPerPixel;                             /* zero when a pixel is not whole bytes */
};

static constexpr SurfacePixels surfacePixels(const SurfacePlane &plane)
{
    const uint32_t pixels = plane.elementPixels ? plane.elementPixels : 1;
    const uint32_t bytesPerPixel = plane.bytesPerElement % pixels ? 0 : plane.bytesPerElement / pixels;
    return {plane.offset, plane.compressionType == SurfaceCompressionUniversal ? (plane.width * bytesPerPixel + 63) & ~uint64_t(63)
                                                                               : plane.bytesPerRow, bytesPerPixel};
}
#endif
