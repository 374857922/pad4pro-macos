// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "StatusPopoverView.h"
#include <assert.h>

static ErhaiPanelModel *model(void) {
    ErhaiPanelModel *m = [[ErhaiPanelModel alloc] init];
    m.deviceName = @"Mac";
    m.deviceSymbol = @"desktopcomputer";
    m.macOSLabel = @"macOS";
    m.toolVersionLabel = @"v1.0.0";
    m.profileLabel = @"";
    m.clusterNames = @[];
    m.controls = @[];
    return m;
}

static unsigned truncated(NSView *view) {
    unsigned n = 0;
    for (NSView *sub in view.subviews) {
        if (sub.hidden) continue;
        if ([sub isKindOfClass:[NSTextField class]]) {
            NSTextField *f = (NSTextField *)sub;
            CGFloat need = [f.cell cellSizeForBounds:NSMakeRect(0, 0, CGFLOAT_MAX, f.frame.size.height)].width;
            if (need > f.frame.size.width + 0.5) {
                fprintf(stderr, "truncated: \"%s\" needs %.1f, has %.1f\n", f.stringValue.UTF8String, need,
                        f.frame.size.width);
                ++n;
            }
        }
        n += truncated(sub);
    }
    return n;
}

// Memory of 8 to 128 GiB nearly full, swap up to tens of GiB, every pressure level, high load and temperature:
// no text in the panel may be cut off.
static void testNothingTruncated(void) {
    assert(![NSLocalizedString(@"panel.cpu.title", nil) isEqualToString:@"panel.cpu.title"]);
    ErhaiPanelModel *m = model();
    m.clusterNames = @[@"Prime", @"Perf"];
    m.hasClusterFreq = m.hasCpuTemp = m.hasSpeedLimit = YES;
    m.controls = ErhaiMakeControls([ErhaiProfile load], NO);
    ErhaiStatusPrefs prefs = { .showCpu = YES, .showPanelCompute = YES, .showPanelNetwork = YES,
                               .showPanelPower = YES, .expandAllDetails = YES };
    ErhaiStatusPopoverController *c = [[ErhaiStatusPopoverController alloc] initWithModel:m prefs:prefs];
    NSView *root = c.view;
    const uint64_t gib = 1ULL << 30;
    const double totals[] = { 8, 16, 24, 64, 128 };
    const double swaps[] = { 0, 0.1, 9.96, 45.5, 99.4 };
    const int pressures[] = { 1, 2, 4 };
    double history[kErhaiSparklineCap] = { 0 };
    unsigned failures = 0;
    for (unsigned t = 0; t < 5; ++t) {
        for (unsigned w = 0; w < 5; ++w) {
            for (unsigned p = 0; p < 3; ++p) {
                ErhaiCpuSample cpu = { .valid = YES, .totalPercent = 100, .userPercent = 55, .systemPercent = 45 };
                uint64_t total = (uint64_t)(totals[t] * gib);
                ErhaiMemSample mem = { .valid = YES, .totalBytes = total, .usedBytes = total / 1000 * 999,
                                       .appBytes = total / 10 * 7, .wiredBytes = total / 10 * 2,
                                       .compressedBytes = total / 10, .availableBytes = total / 1000,
                                       .usedPercent = 99.9 };
                ErhaiMenuDetails d = { .available = ErhaiAvailableClusterFreq | ErhaiAvailableCpuTemp |
                                                    ErhaiAvailableSpeedLimit,
                                       .clusterCount = 2, .cpuTempValid = YES, .cpuTempC = 105,
                                       .speedLimitValid = YES, .speedLimitPct = 100, .loadValid = YES,
                                       .load = { 123.45, 110.5, 99.9 }, .swapValid = YES,
                                       .swapUsedBytes = (uint64_t)(swaps[w] * gib), .pressureValid = YES,
                                       .pressureLevel = pressures[p] };
                d.clusters[0] = (ErhaiClusterInfo){ .cores = 2, .nameIndex = 0, .freqValid = YES, .mhz = 4320,
                                                    .limitMhz = 4320 };
                d.clusters[1] = (ErhaiClusterInfo){ .cores = 6, .nameIndex = 1, .freqValid = YES, .mhz = 3530,
                                                    .limitMhz = 3530 };
                ErhaiNetSample net = { .valid = YES };
                ErhaiPowerSample power = { .valid = NO };
                [c updateWithCpu:cpu cpuSparkline:history cpuCount:0 memory:mem details:d network:net
                     rxSparkline:history txSparkline:history netCount:0 power:power
                    thermalState:NSProcessInfoThermalStateCritical];
                failures += truncated(root);
            }
        }
    }
    assert(failures == 0);
}

int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        ErhaiStatusPrefs prefs = { .showCpu = YES, .showPanelCompute = YES };
        ErhaiStatusPopoverController *controller = [[ErhaiStatusPopoverController alloc] initWithModel:model()
                                                                                                 prefs:prefs];
        NSView *root = controller.view;
        NSView *container = root.subviews.firstObject;
        NSSize dashboard = root.frame.size;
        controller.customizeMode = YES;

        // Stand in for the origin assigned by NSPopover after the mode switch.
        [root setFrameOrigin:NSMakePoint(13, 9)];
        NSRect customize = root.frame;
        assert(!NSEqualSizes(customize.size, dashboard));
        prefs.showCpu = NO;
        [controller setPrefs:prefs];
        assert(NSEqualRects(root.frame, customize));
        assert(NSEqualRects(container.frame, root.bounds));

        controller.customizeMode = NO;
        assert(NSEqualSizes(root.frame.size, dashboard));
        assert(NSEqualPoints(root.frame.origin, customize.origin));
        assert(NSEqualRects(container.frame, root.bounds));

        // When hosted in an NSPopover, relayout must drive NSPopover.contentSize without
        // mutating the content view frame directly (which prevents NSPopover from growing
        // its window when expanding details and clips the top).
        NSPopover *popover = [[NSPopover alloc] init];
        ErhaiStatusPopoverController *hosted = [[ErhaiStatusPopoverController alloc] initWithModel:model() prefs:prefs];
        popover.contentViewController = hosted;
        hosted.owningPopover = popover;
        NSView *hostedRoot = hosted.view;
        NSSize collapsed = hosted.preferredContentSize;
        assert(NSEqualSizes(popover.contentSize, collapsed));
        [hostedRoot setFrameOrigin:NSMakePoint(13, 9)];
        NSRect beforeExpand = hostedRoot.frame;
        hosted.expandAllDetails = YES;
        assert(hosted.preferredContentSize.height > collapsed.height);
        assert(NSEqualSizes(popover.contentSize, hosted.preferredContentSize));
        assert(NSEqualPoints(hostedRoot.frame.origin, beforeExpand.origin));
        assert(NSEqualSizes(hostedRoot.frame.size, beforeExpand.size));

        testNothingTruncated();
    }
    return 0;
}
