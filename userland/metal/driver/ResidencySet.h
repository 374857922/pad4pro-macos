// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#import "Memory.h"

NS_ASSUME_NONNULL_BEGIN

// The driver's own memory is resident for as long as it exists. A surface is only while a submission names it, so what a set is for here
// is to name the surfaces that shaders reach without the encoders knowing.
@interface AdrenoResidencySet : _MTLObjectWithLabel <MTLResidencySet>
- (instancetype)initWithDevice:(AdrenoDevice *)device descriptor:(MTLResidencySetDescriptor *)descriptor;
- (void)forEachSurface:(NS_NOESCAPE void (^)(AdrenoMemory *memory, bool written))visit;
@end

NS_ASSUME_NONNULL_END
