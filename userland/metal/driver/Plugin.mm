// SPDX-License-Identifier: BSD-2-Clause-Patent
// The class the system finds by the accelerator's MetalPluginClassName. IOGPU.framework loads this bundle, makes one for each
// accelerator and gives Metal the device its initializer returns.
#import "Device.h"

#include <os/log.h>
#include <stdlib.h>

__attribute__((visibility("default")))
@interface NativeAdrenoMetalDevice : IOGPUMetalDevice
- (id)initWithAcceleratorPort:(io_service_t)port;
@end

namespace {

// Neither the display nor other processes read a compressed surface of Apple's, and Core Animation asks its settings and not the device
// whether to make one. Only the compositor's display code reads the variable, which an application's threads could be reading.
void keepSurfacesUncompressed() {
    CFPreferencesSetAppValue(CFSTR("CAEnableFramebufferCompression"), kCFBooleanFalse, kCFPreferencesCurrentApplication);
    CFPreferencesSetAppValue(CFSTR("CAEnableIOSurfaceCompression"), kCFBooleanFalse, kCFPreferencesCurrentApplication);
    if (!strcmp(getprogname(), "WindowServer")) setenv("CA_DISABLE_FRAMEBUFFER_COMPRESSION", "1", 1);
}

}  // namespace

@implementation NativeAdrenoMetalDevice

- (id)initWithAcceleratorPort:(io_service_t)port {
    static AdrenoDevice *device;
    static NSMutableArray *shells = [NSMutableArray array];
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        keepSurfacesUncompressed();
        device = [[AdrenoDevice alloc] initWithAccelerator:port];
        if (!device) os_log_error(OS_LOG_DEFAULT, "Adreno Metal: no device in %{public}s", getprogname());
    });
    // The superclass has no user client to open, and its dealloc would close one, so this object is never let go.
    @synchronized(shells) { [shells addObject:self]; }
    return (id)device;
}

@end
