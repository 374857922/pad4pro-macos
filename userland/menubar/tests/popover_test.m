// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "StatusPopoverView.h"
#include <assert.h>

static ErhaiPanelModel *model(void) {
    ErhaiPanelModel *m = [[ErhaiPanelModel alloc] init];
    m.deviceName = @"Mac";
    m.deviceSymbol = @"desktopcomputer";
    m.macOSLabel = @"macOS";
    m.clusterNames = @[];
    m.controls = @[];
    return m;
}

// The panel as the profile given with -ProfilePath configures it, every control shown.
static ErhaiPanelModel *profileModel(ErhaiProfile *profile) {
    ErhaiPanelModel *m = model();
    m.deviceName = @"Tablet Pro";
    m.deviceSymbol = profile.deviceSymbol ?: @"desktopcomputer";
    m.macOSLabel = @"macOS 27.2.1";
    m.platformVersion = @"0.14.0";
    m.platformCommit = @"abc1234";
    m.clusterNames = profile.clusterNames;
    m.gpuName = [[profile source:kErhaiSlotGpuName] string];
    m.fastChargeMarker = profile.fastChargeMarker;
    m.hasClusterFreq = m.hasCpuTemp = m.hasSpeedLimit = YES;
    m.hasBootSwitch = profile.bootSwitch != nil;
    m.controls = ErhaiMakeControls(profile, NO);
    NSMutableDictionary *shown = [NSMutableDictionary dictionary];
    for (ErhaiControl *c in m.controls) shown[ErhaiPrefControlInPanel(c.identifier)] = @YES;
    [[NSUserDefaults standardUserDefaults] registerDefaults:shown];
    return m;
}

static void feed(ErhaiStatusPopoverController *c, double totalGiB, double swapGiB, int pressure) {
    const uint64_t gib = 1ULL << 30;
    double history[kErhaiSparklineCap] = { 10, 20, 15, 30, 25, 23 };
    ErhaiCpuSample cpu = { .valid = YES, .totalPercent = 23, .userPercent = 15, .systemPercent = 8 };
    uint64_t total = (uint64_t)(totalGiB * gib);
    ErhaiMemSample mem = { .valid = YES, .totalBytes = total, .usedBytes = total / 1000 * 999,
                           .appBytes = total / 10 * 7, .wiredBytes = total / 10 * 2, .compressedBytes = total / 10,
                           .availableBytes = total / 1000, .usedPercent = 99.9 };
    ErhaiMenuDetails d = { .available = ErhaiAvailableClusterFreq | ErhaiAvailableCpuTemp | ErhaiAvailableSpeedLimit |
                                        ErhaiAvailableGpuFreq | ErhaiAvailableBrightness,
                           .clusterCount = 2, .cpuTempValid = YES, .cpuTempC = 45, .speedLimitValid = YES,
                           .speedLimitPct = 100, .loadValid = YES, .load = { 1.5, 1.2, 0.9 }, .swapValid = YES,
                           .swapUsedBytes = (uint64_t)(swapGiB * gib), .pressureValid = YES,
                           .pressureLevel = pressure, .gpuIrqActive = YES, .gpuTempValid = YES, .gpuTempC = 105,
                           .skinTempValid = YES, .skinTempC = 55, .gpuFreqValid = YES, .gpuMaxMhz = 1100,
                           .gpuLimitMhz = 900, .displayValid = YES, .displayWidthPx = 2800,
                           .displayHeightPx = 2000, .displayRefreshHz = 144, .brightnessValid = YES,
                           .brightnessPct = 50, .storageValid = YES, .storageTotalBytes = 476 * gib,
                           .storageUsedBytes = 100 * gib, .uptimeValid = YES, .uptimeSeconds = 11520 };
    d.clusters[0] = (ErhaiClusterInfo){ .cores = 2, .nameIndex = 0, .freqValid = YES, .mhz = 4320, .limitMhz = 4320 };
    d.clusters[1] = (ErhaiClusterInfo){ .cores = 6, .nameIndex = 1, .freqValid = YES, .mhz = 3532.8,
                                        .limitMhz = 3532.8 };
    ErhaiNetSample net = { .valid = YES, .activeLink = YES, .primaryKind = ErhaiNetLinkWiFi, .primaryInterface = "en0",
                           .rxBytesPerSec = 1258291, .txBytesPerSec = 30720 };
    ErhaiPowerSample p = { .valid = YES, .batteryInstalled = YES, .online = YES, .charging = YES, .percent = 76,
                           .temperatureC = 32, .temperatureValid = YES, .timeToFullMin = 25,
                           .timeToEmptyMin = 65535, .adapterWatts = 80, .adapterDescription = "PD 3.0",
                           .healthValid = YES, .healthPct = 100, .cyclesValid = YES, .cycleCount = 1500,
                           .telemetryValid = YES, .systemVoltageInMv = 11000, .systemCurrentInMa = 5900,
                           .systemPowerInMw = 65000, .batteryPowerMw = 50000, .systemLoadMw = 15000 };
    [c updateWithCpu:cpu cpuSparkline:history cpuCount:6 memory:mem details:d network:net rxSparkline:history
         txSparkline:history netCount:6 power:p thermalState:NSProcessInfoThermalStateCritical];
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

// Memory of 8 to 128 GiB nearly full, swap up to tens of GiB, every pressure level: no text may be cut off.
static void testNothingTruncated(ErhaiProfile *profile) {
    ErhaiStatusPrefs prefs = { .showCpu = YES, .showPanelCompute = YES, .showPanelNetwork = YES,
                               .showPanelPower = YES, .showPanelBootSwitch = YES, .expandAllDetails = YES };
    ErhaiStatusPopoverController *c = [[ErhaiStatusPopoverController alloc] initWithModel:profileModel(profile)
                                                                                    prefs:prefs];
    NSView *root = c.view;
    const double totals[] = { 8, 16, 24, 64, 128 };
    const double swaps[] = { 0, 0.1, 9.96, 45.5, 99.4 };
    const int pressures[] = { 1, 2, 4 };
    unsigned failures = 0;
    for (unsigned t = 0; t < 5; ++t) {
        for (unsigned w = 0; w < 5; ++w) {
            for (unsigned p = 0; p < 3; ++p) {
                feed(c, totals[t], swaps[w], pressures[p]);
                failures += truncated(root);
            }
        }
    }
    assert(failures == 0);
}

// With a profile like the tablet's, the cards stand where the panel before device profiles put them (that layout's
// frames for the same data), the power card 17 points taller for its battery health row and the cards below it
// lower by as much, the quick controls' card between the expand button and the boot switch.
static void testTabletFrames(ErhaiProfile *profile) {
    static const struct { const char *card; BOOL expanded; NSRect frame; } expected[] = {
        { "computeRow", YES, { { 0, 0 }, { 336, 162 } } },
        { "netCard", YES, { { 0, 170 }, { 336, 120 } } },
        { "powerCard", YES, { { 0, 298 }, { 336, 136 + 17 } } },
        { "hwCard", YES, { { 0, 442 + 17 }, { 336, 94 } } },
        { "expandToggleBtn", YES, { { 0, 544 + 17 }, { 336, 28 } } },
        { "computeRow", NO, { { 0, 0 }, { 336, 88 } } },
        { "netCard", NO, { { 0, 96 }, { 336, 78 } } },
        { "powerCard", NO, { { 0, 182 }, { 336, 80 } } },
        { "expandToggleBtn", NO, { { 0, 270 }, { 336, 28 } } },
    };
    for (int expanded = 0; expanded < 2; ++expanded) {
        ErhaiStatusPrefs prefs = { .showCpu = YES, .showPanelCompute = YES, .showPanelNetwork = YES,
                                   .showPanelPower = YES, .showPanelBootSwitch = YES, .expandAllDetails = expanded };
        ErhaiStatusPopoverController *c = [[ErhaiStatusPopoverController alloc] initWithModel:profileModel(profile)
                                                                                        prefs:prefs];
        (void)c.view;
        NSMutableArray *targets = [NSMutableArray array];
        for (ErhaiBootTarget *t in profile.bootSwitch.targets) if (t.button) [targets addObject:t];
        [c updateBootTargets:targets pendingLabel:nil];
        feed(c, 16, 0, 1);
        for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
            if (expected[i].expanded != expanded) continue;
            NSView *v = [c valueForKey:[NSString stringWithUTF8String:expected[i].card]];
            assert(!v.hidden && NSEqualRects(v.frame, expected[i].frame));
        }
        NSView *controls = [c valueForKey:@"controlsCard"];
        NSView *boot = [c valueForKey:@"switchCard"];
        NSView *expand = [c valueForKey:@"expandToggleBtn"];
        assert(NSMinY(controls.frame) == NSMaxY(expand.frame) + 8.0);
        assert(NSMinY(boot.frame) == NSMaxY(controls.frame) + 8.0 && NSEqualSizes(boot.frame.size, NSMakeSize(336, 86)));
    }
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

        // Run with -ProfilePath naming the tablet's profile and the localizations beside the binary.
        assert(![NSLocalizedString(@"panel.cpu.title", nil) isEqualToString:@"panel.cpu.title"]);
        ErhaiProfile *profile = [ErhaiProfile load];
        assert(profile.bootSwitch && profile.controls.count > 0);
        testNothingTruncated(profile);
        testTabletFrames(profile);
    }
    return 0;
}
