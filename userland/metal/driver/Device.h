// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#import "Formats.h"
#include "../backend/adreno.h"

#include <atomic>
#include <functional>

NS_ASSUME_NONNULL_BEGIN

@class AdrenoBuffer, AdrenoMemory, AdrenoQueue;

// The one Metal device of a process.
@interface AdrenoDevice : _MTLDevice <MTLDeviceSPI> {
@public
    adreno::Device *_gpu;
    std::atomic<uint64_t> _allocatedBytes;
}
- (nullable instancetype)initWithAccelerator:(io_service_t)accelerator;
@property (nonatomic, readonly) uint64_t registryID;

// The memory of SURFACE; the same object for as long as one is in use, so everything made of it is one resource.
- (nullable AdrenoMemory *)memoryOfSurface:(IOSurfaceRef)surface;

// What the unfinished command buffers of the device's queues use.
- (void)add:(AdrenoQueue *)queue;
- (bool)isUsing:(AdrenoMemory *)memory;
- (void)waitForUseOf:(AdrenoMemory *)memory;

// Records work outside any command buffer, runs it and waits for it: false when the GPU failed.
- (bool)run:(const std::function<void(VkCommandBuffer)> &)record on:(AdrenoMemory *)memory;
@end

// Capabilities.mm: every answer about what the device can do.
@interface AdrenoDevice (Capabilities)
@end

// Compiler.mm: how functions get compiled.
@interface AdrenoDevice (Compiler)
- (nullable MTLCompiler *)newCompiler;
@end

void logRefusal(NSString *what);                       // once per text and process, to the unified log

// Methods that have nothing behind them: a command, which fails its command buffer naming itself, and one that makes an object, which
// makes none. tests/metal/driver_contract.py knows them by their section.
#define REFUSAL __attribute__((section("__TEXT,__refused,regular,pure_instructions")))
#define REFUSED(...) - (void)__VA_ARGS__ REFUSAL { [self refuse:_cmd]; }
#define REFUSED_OBJECT(...) - (id)__VA_ARGS__ REFUSAL { logRefusal(NSStringFromSelector(_cmd)); return nil; }

NSError *driverError(NSString *text);

NS_ASSUME_NONNULL_END
