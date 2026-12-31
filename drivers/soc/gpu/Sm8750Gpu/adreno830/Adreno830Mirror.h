/* SPDX-License-Identifier: MIT */
#pragma once
#include "Adreno830Scale.h"

/* macOS 26C91 IOSurfaceAcceleratorTransformSurface, prepareTransformRectangles and prepareTransformBuffersAndOptions.
 * The source is in 16.16 pixels, the destination in whole pixels. An absent rectangle is all zeros. */
struct MirrorRequest {
    uint32_t source,destination;
    uint64_t callback,context,info,options,from[4];
    uint32_t width,height;
    uint64_t swap[2];
    uint32_t to[4],targetWidth,targetHeight;
    struct Event {uint32_t port,pad;uint64_t wait,signal;} events[2];
    uint8_t extra[0x110-0xa8];
    /* prepareTransformBuffersAndOptions (26C91) clears both type words of each 0x28 byte entry. */
    struct Color {uint32_t type,data[4],second,more[4];} colors[4];
};
static_assert(sizeof(MirrorRequest)==0x1b0 && __builtin_offsetof(MirrorRequest,from)==0x28 &&
              __builtin_offsetof(MirrorRequest,to)==0x60 && __builtin_offsetof(MirrorRequest,events)==0x78 &&
              __builtin_offsetof(MirrorRequest,colors)==0x110);

/* WindowServer clone of an RGB frame. Refuse transforms or synchronization that this path cannot perform. */
inline IOReturn mirrorGeometry(const MirrorRequest &q,GpuScale &r)
{
    if(!q.source || !q.destination || q.source==q.destination)return kIOReturnBadArgument;
    if(q.events[0].port || q.events[1].port || q.swap[0] || q.swap[1])return kIOReturnUnsupported;
    for(const auto &c:q.colors)if(c.type || c.second)return kIOReturnUnsupported;
    /* 26C91 prepareTransformBuffersAndOptions: OptOutBlitClip, DitherControl (0 or default 1), ZeroFill,
     * DestinationSurfaceDisplayBound (+0x914). The following bit is SymmetricScaling (+0x934). */
    constexpr uint64_t allowed=(1ull<<8)|(1ull<<13)|(1ull<<30)|(1ull<<53);
    if(q.options&~allowed)return kIOReturnUnsupported;
    /* GRAS_A2D_DEST_TL/BR are 14 bits per coordinate; never narrow an unchecked coordinate. */
    if(!q.width || !q.height || !q.targetWidth || !q.targetHeight || q.width>16384 || q.height>16384 ||
       q.targetWidth>16384 || q.targetHeight>16384)return kIOReturnBadArgument;
    for(uint64_t v:q.from)if(v>uint64_t(16384)<<16 || (v&65535))return kIOReturnUnsupported;
    for(uint32_t v:q.to)if(v>16384)return kIOReturnBadArgument;
    r.width=q.width;r.height=q.height;r.targetWidth=q.targetWidth;r.targetHeight=q.targetHeight;
    r.source={int(q.from[0]>>16),int(q.from[1]>>16),int(q.from[2]>>16),int(q.from[3]>>16)};
    r.destination={int(q.to[0]),int(q.to[1]),int(q.to[2]),int(q.to[3])};
    if(!(q.from[0]|q.from[1]|q.from[2]|q.from[3]))r.source={0,0,int(r.width),int(r.height)};
    if(!(q.to[0]|q.to[1]|q.to[2]|q.to[3]))r.destination={0,0,int(r.targetWidth),int(r.targetHeight)};
    return r.source.in(r.width,r.height) && r.destination.in(r.targetWidth,r.targetHeight)?kIOReturnSuccess:kIOReturnBadArgument;
}

struct MirrorSurface {
    OSObject *object=nullptr;
    MirrorSurface()=default;
    MirrorSurface(const MirrorSurface &)=delete;
    MirrorSurface &operator=(const MirrorSurface &)=delete;
    ~MirrorSurface() {if(object)object->release();}
    IOMemoryDescriptor *memory;
    uint64_t offset,bytes;
    SurfacePixels pixels;
    uint32_t format;

    bool fits(uint32_t width,uint32_t height) const
    {
        /* Limit the pitch to one full 14-bit row of RGhA. A830Regs.h: 64-byte base and pitch, UBWC flags on pages. */
        if(!object || !width || !height || !memory || !bytes || bytes>GpuMemoryMaxBytes || offset>memory->getLength() || bytes>memory->getLength()-offset ||
           pixels.offset>=bytes || pixels.bytesPerRow<uint64_t(width)*pixels.bytesPerPixel ||
           pixels.bytesPerRow>16384*8 || ((offset+pixels.offset)|pixels.bytesPerRow)&63)return false;
        if(pixels.flagsBytes && offset%GpuPageSize)return false;
        return gpuScaleBytes(pixels,height)<=bytes;
    }
};

/* useSurface consumes the lookup reference even on failure (GpuResidency.cpp). */
inline IOReturn mirrorDraw(Adreno830Scaler &scaler,GpuDevice &device,GpuConnection *connection,GpuScale &r,
                           MirrorSurface &from,MirrorSurface &to,bool clear)
{
    if(from.object==to.object || from.memory==to.memory || !from.fits(r.width,r.height) || !to.fits(r.targetWidth,r.targetHeight))
        return kIOReturnBadArgument;
    /* GopCompose.h: XR black and white are 384 and 894. Scaling preserves codes and cannot change this range. */
    if((from.format==0x77333072)!=(to.format==0x77333072))return kIOReturnUnsupported;
    r.format=from.format;r.pixels=from.pixels;
    if(!adreno830ScaleSource(r))return kIOReturnUnsupported;
    Adreno830Output output{to.pixels,0,clear};
    if(to.pixels.flagsBytes)output.format=A8XX_FMT6_10_10_10_2_UNORM_DEST|A8XX_A2D_BUFFER_UBWC;
    else if(to.format==0x42475241)output.format=A8XX_FMT6_8_8_8_8_UNORM|A8XX_A2D_BUFFER_BGRA;
    else if(to.format==0x6c313072 || to.format==0x77333072)output.format=A8XX_FMT6_10_10_10_2_UNORM_DEST|A8XX_A2D_BUFFER_BGRA;
    else return kIOReturnUnsupported;
    const auto import=[&](MirrorSurface &s,GpuBoCreated &bo) {
        OSObject *object=s.object;s.object=nullptr;
        return device.useSurface(connection,object,s.memory,s.offset,s.bytes,&bo);
    };
    GpuBoCreated source{},target{};
    IOReturn status=import(from,source);
    if(status)return status;
    status=import(to,target);
    if(!status) {
        status=scaler.submit(r,source,target,&output);
        device.closeHandle(connection,target.handle);
    }
    device.closeHandle(connection,source.handle);
    return status;
}

/* Copy the unaligned IOKit input once. A rejected transfer must not also complete through the run loop. */
template<class Draw,class Notify>
IOReturn mirrorTransfer(const void *input,size_t size,bool port,Draw draw,Notify notify)
{
    if(!input || size!=sizeof(MirrorRequest))return kIOReturnBadArgument;
    MirrorRequest q;
    __builtin_memcpy(&q,input,sizeof q);
    GpuScale r{};
    IOReturn result=mirrorGeometry(q,r);
    if(result)return result;
    if(q.callback && !port)return kIOReturnNotReady;
    result=draw(q,r);
    return result || !q.callback?result:notify(q);
}
