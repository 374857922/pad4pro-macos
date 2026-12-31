// SPDX-License-Identifier: BSD-2-Clause-Patent
// WindowServer's virtual display copies an IOSurface through IOSurfaceAccelerator even when no physical output scales it.
#pragma once
#include "Adreno830Mirror.h"
#include <sys/kernel_types.h>

extern "C" {
proc_t current_proc(void);
int csproc_get_platform_binary(proc_t);
const char *cs_identity_get(proc_t);
}

// IOSurface.kext, as in NativeGopDisplay::framePixels. Accept only a single RGB image.
uint32_t mirrorFormat(const OSObject *) __asm("__ZNK9IOSurface14getPixelFormatEv");
uint64_t mirrorWidth(const OSObject *) __asm("__ZNK9IOSurface8getWidthEv");
uint64_t mirrorHeight(const OSObject *) __asm("__ZNK9IOSurface9getHeightEv");
uint64_t mirrorBase(const OSObject *) __asm("__ZNK9IOSurface13getBaseOffsetEv");
uint64_t mirrorPitch(const OSObject *) __asm("__ZNK9IOSurface14getBytesPerRowEv");
uint32_t mirrorPlanes(const OSObject *) __asm("__ZNK9IOSurface13getPlaneCountEv");
uint64_t mirrorPlaneOffset(const OSObject *, uint32_t) __asm("__ZNK9IOSurface14getPlaneOffsetEj");
uint64_t mirrorPlanePitch(const OSObject *, uint32_t) __asm("__ZNK9IOSurface19getPlaneBytesPerRowEj");
uint64_t mirrorPlaneWidth(const OSObject *, uint32_t) __asm("__ZNK9IOSurface13getPlaneWidthEj");
uint64_t mirrorPlaneHeight(const OSObject *, uint32_t) __asm("__ZNK9IOSurface14getPlaneHeightEj");
uint64_t mirrorElementBytes(const OSObject *, uint32_t) __asm("__ZNK9IOSurface23getPlaneBytesPerElementEj");
uint32_t mirrorElementWidth(const OSObject *, uint32_t) __asm("__ZNK9IOSurface20getPlaneElementWidthEj");
uint32_t mirrorElementHeight(const OSObject *, uint32_t) __asm("__ZNK9IOSurface21getPlaneElementHeightEj");
uint32_t mirrorCompression(const OSObject *, uint32_t) __asm("__ZNK9IOSurface25getCompressionTypeOfPlaneEj");

static IOReturn mirrorLookup(MirrorSurface &s, task_t task, uint32_t id, uint32_t width, uint32_t height)
{
  OSObject *o = s.object = GpuSurfaceLookUp(task, id);
  if (!o) return kIOReturnNotPermitted;
  if (mirrorWidth(o) != width || mirrorHeight(o) != height || mirrorPlanes(o) > 1) return kIOReturnBadArgument;
  s.memory = surfaceMemory(o);
  s.offset = surfaceOffset(o);
  s.bytes = surfaceBytes(o);
  s.format = mirrorFormat(o);
  switch (s.format) {
  case 0x26424741: s.format = 0x42475241; break; // &BGA
  case 0x266c3172: s.format = 0x6c313072; break; // &l1r
  case 0x26773372: s.format = 0x77333072; break; // &w3r
  case 0x42475241:
  case 0x6c313072:
  case 0x77333072:
  case 0x52476841:
    s.pixels = {mirrorBase(o), mirrorPitch(o), s.format == 0x52476841 ? 8u : 4u, 0, 0};
    return kIOReturnSuccess;
  default: return kIOReturnUnsupported;
  }
  if (mirrorPlanes(o) != 1 || mirrorPlaneWidth(o, 0) != width || mirrorPlaneHeight(o, 0) != height ||
      mirrorElementBytes(o, 0) != 4 || mirrorElementWidth(o, 0) != 1 || mirrorElementHeight(o, 0) != 1 ||
      mirrorPlaneOffset(o, 0) >= s.bytes || s.bytes > GpuMemoryMaxBytes)
    return kIOReturnBadArgument;
  s.pixels = surfacePixels({mirrorPlaneOffset(o, 0), width, height, mirrorPlanePitch(o, 0), 4, 1, mirrorCompression(o, 0), 1, s.bytes});
  return kIOReturnSuccess;
}

class IOSurfaceScalerClient final : public IOUserClient {
  OSDeclareFinalStructors(IOSurfaceScalerClient)
  task_t owner = nullptr;
  IOLock *lock = nullptr;
  mach_port_t port = MACH_PORT_NULL;
  Adreno830Scaler scaler;
  IOReturn copy(const MirrorRequest &q, GpuScale &r);
  IOReturn notify(const MirrorRequest &q);
public:
  bool prepare(task_t task) { owner = task; lock = IOLockAlloc(); return lock != nullptr; }
  IOReturn registerNotificationPort(mach_port_t, UInt32, io_user_reference_t) override;
  IOReturn externalMethod(uint32_t, IOExternalMethodArguments *, IOExternalMethodDispatch *, OSObject *, void *) override;
  IOReturn clientClose() override;
  void free() override;
};
OSDefineMetaClassAndFinalStructors(IOSurfaceScalerClient, IOUserClient)

IOReturn IOSurfaceScalerClient::registerNotificationPort(mach_port_t next, UInt32 type, io_user_reference_t)
{
  if (type) return kIOReturnBadArgument;
  IOLockLock(lock);
  const bool open = owner && current_task() == owner;
  if (open) {
    if (port) releaseNotificationPort(port);
    port = next;
  }
  IOLockUnlock(lock);
  return open ? kIOReturnSuccess : kIOReturnNotPermitted;
}

IOReturn IOSurfaceScalerClient::copy(const MirrorRequest &q, GpuScale &r)
{
  MirrorSurface from, to;
  IOReturn result = mirrorLookup(from, owner, q.source, r.width, r.height);
  if (result) return result;
  result = mirrorLookup(to, owner, q.destination, r.targetWidth, r.targetHeight);
  if (result) return result;
  auto *device = GpuStarted();
  if (!device) return kIOReturnNotReady;
  if (!scaler.ready()) {
    result = startScaler(device, scaler, "mirror");
    if (result) return result;
  }
  return mirrorDraw(scaler, *device, scaler.connection(), r, from, to, q.options & (1ull << 30));
}

IOReturn IOSurfaceScalerClient::notify(const MirrorRequest &q)
{
  // QuartzCore msr_transfer_complete(context, status, info). Keep the notification right until the send returns.
  OSAsyncReference64 reference{};
  setAsyncReference64(reference, port, q.callback, q.context, owner);
  io_user_reference_t info = q.info;
  return sendAsyncResult64WithOptions(reference, kIOReturnSuccess, &info, 1, 0);
}

IOReturn IOSurfaceScalerClient::externalMethod(uint32_t selector, IOExternalMethodArguments *a, IOExternalMethodDispatch *, OSObject *, void *)
{
  // IOSurfaceAcceleratorCreate ignores a refused property (selector 10). Only TransformSurface has work for the GPU.
  if (selector != 1) return kIOReturnUnsupported;
  if (!a || a->scalarInputCount || a->scalarOutputCount || a->structureInputDescriptor || a->structureOutputDescriptor ||
      a->structureOutputSize) return kIOReturnBadArgument;
  IOLockLock(lock);
  IOReturn status = kIOReturnNotPermitted;
  if (owner && current_task() == owner)
    status = mirrorTransfer(a->structureInput, a->structureInputSize, port != MACH_PORT_NULL,
                            [this](const MirrorRequest &q, GpuScale &r) { return copy(q, r); },
                            [this](const MirrorRequest &q) { return notify(q); });
  IOLockUnlock(lock);
  return status;
}

IOReturn IOSurfaceScalerClient::clientClose()
{
  IOLockLock(lock);
  owner = nullptr;
  IOLockUnlock(lock);
  terminate();
  return kIOReturnSuccess;
}

void IOSurfaceScalerClient::free()
{
  scaler.stop();
  if (port) releaseNotificationPort(port);
  if (lock) IOLockFree(lock);
  IOUserClient::free();
}

// IOSurfaceAcceleratorCreate (26C91) matches this class by name and opens type zero.
class AppleM2ScalerCSCDriver final : public IOService {
  OSDeclareFinalStructors(AppleM2ScalerCSCDriver)
public:
  bool start(IOService *provider) override;
  IOReturn newUserClient(task_t, void *, UInt32, OSDictionary *, IOUserClient **) override;
};
OSDefineMetaClassAndFinalStructors(AppleM2ScalerCSCDriver, IOService)

bool AppleM2ScalerCSCDriver::start(IOService *provider)
{
  if (!IOService::start(provider)) return false;
  registerService();
  return true;
}

IOReturn AppleM2ScalerCSCDriver::newUserClient(task_t task, void *security, UInt32 type, OSDictionary *properties, IOUserClient **out)
{
  *out = nullptr;
  if (type) return kIOReturnUnsupported;
  // Same render server as TurnipMetal's GpuUserClient.cpp. Never give a program a desktop queue.
  proc_t process = current_proc();
  const char *identity = process && csproc_get_platform_binary(process) ? cs_identity_get(process) : nullptr;
  if (task != current_task() || !identity || strcmp(identity, "com.apple.WindowServer")) return kIOReturnNotPermitted;
  auto *client = new IOSurfaceScalerClient;
  if (!client) return kIOReturnNoMemory;
  if (!client->initWithTask(task, security, type, properties) || !client->prepare(task) || !client->attach(this) || !client->start(this)) {
    if (client->getProvider()) client->detach(this);
    client->release();
    return kIOReturnNoResources;
  }
  *out = client;
  return kIOReturnSuccess;
}
