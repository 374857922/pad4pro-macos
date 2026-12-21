// SPDX-License-Identifier: BSD-2-Clause-Patent
// ErhaiStatus: a lightweight macOS menu bar utility. Shows live CPU, memory, network and power telemetry in a Retina
// menu bar item and a Control Center–style popover; a device profile adds its own readings, quick controls and a
// switch to restart into other operating systems.
#import <AppKit/AppKit.h>
#import <IOKit/ps/IOPowerSources.h>
#import <QuartzCore/QuartzCore.h>
#import <ServiceManagement/ServiceManagement.h>
#import "BootSwitch.h"
#import "Controls.h"
#import "MenuBarRenderer.h"
#import "Profile.h"
#import "StatusFormat.h"
#import "StatusPopoverView.h"
#import "StatusPrefs.h"
#import "SystemMetrics.h"
#import "UpdateChecker.h"
#include <math.h>
#include <time.h>

static NSString *const kToolRepository = @"yzddmr6/ErhaiStatus";
static NSString *const kToolURL = @"https://github.com/yzddmr6/ErhaiStatus";
static NSString *const kToolAuthor = @"yzddmr6";

static NSString *L(NSString *key) {
    return NSLocalizedString(key, nil);
}

static NSString *shortMacOSVersion(void) {
    NSOperatingSystemVersion v = [NSProcessInfo processInfo].operatingSystemVersion;
    NSString *num = v.patchVersion
        ? [NSString stringWithFormat:@"%ld.%ld.%ld", (long)v.majorVersion, (long)v.minorVersion, (long)v.patchVersion]
        : [NSString stringWithFormat:@"%ld.%ld", (long)v.majorVersion, (long)v.minorVersion];
    return [@"macOS " stringByAppendingString:num];
}

// The platform's version file: the version on the first line, then key=value lines such as commit=.
static void readPlatformVersion(NSString *path, NSString **version, NSString **commit) {
    NSString *text = path ? [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil] : nil;
    for (NSString *raw in [text componentsSeparatedByCharactersInSet:[NSCharacterSet newlineCharacterSet]]) {
        NSString *line = [raw stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        if (line.length == 0) continue;
        if (!*version) *version = line;
        else if ([line hasPrefix:@"commit="]) *commit = [line substringFromIndex:7];
    }
}

static NSDictionary<NSString *, id> *codeDefaults(NSArray<ErhaiControl *> *controls) {
    NSMutableDictionary *d = [@{
        kPrefShowCpu:             @YES,
        kPrefShowMemory:          @YES,
        kPrefShowBarNetwork:      @YES,
        kPrefShowPower:           @YES,
        kPrefShowPowerOnBattery:  @NO,
        kPrefBarNetDualStacked:   @NO,
        kPrefShowPanelCompute:    @YES,
        kPrefShowPanelNetwork:    @YES,
        kPrefShowPanelPower:      @YES,
        kPrefShowPanelBootSwitch: @YES,
        kPrefExpandAllDetails:    @NO,
        kPrefRefreshIntervalSec:  @(2.0),
    } mutableCopy];
    for (ErhaiControl *c in controls) {
        d[ErhaiPrefControlInPanel(c.identifier)] = @YES;
        d[ErhaiPrefControlInBar(c.identifier)] = @NO;
    }
    return d;
}

static ErhaiStatusPrefs loadStatusPrefs(NSUserDefaults *d) {
    ErhaiStatusPrefs p;
    p.showCpu = [d boolForKey:kPrefShowCpu];
    p.showMemory = [d boolForKey:kPrefShowMemory];
    p.showBarNetwork = [d boolForKey:kPrefShowBarNetwork];
    p.showPower = [d boolForKey:kPrefShowPower];
    p.showPowerOnBattery = [d boolForKey:kPrefShowPowerOnBattery];
    p.barNetDualStacked = [d boolForKey:kPrefBarNetDualStacked];
    p.showPanelCompute = [d boolForKey:kPrefShowPanelCompute];
    p.showPanelNetwork = [d boolForKey:kPrefShowPanelNetwork];
    p.showPanelPower = [d boolForKey:kPrefShowPanelPower];
    p.showPanelBootSwitch = [d boolForKey:kPrefShowPanelBootSwitch];
    p.expandAllDetails = [d boolForKey:kPrefExpandAllDetails];
    p.refreshIntervalSec = erhai_clamp_refresh_interval([d doubleForKey:kPrefRefreshIntervalSec]);
    return p;
}

static void saveStatusPrefs(NSUserDefaults *d, ErhaiStatusPrefs p) {
    [d setBool:p.showCpu forKey:kPrefShowCpu];
    [d setBool:p.showMemory forKey:kPrefShowMemory];
    [d setBool:p.showBarNetwork forKey:kPrefShowBarNetwork];
    [d setBool:p.showPower forKey:kPrefShowPower];
    [d setBool:p.showPowerOnBattery forKey:kPrefShowPowerOnBattery];
    [d setBool:p.barNetDualStacked forKey:kPrefBarNetDualStacked];
    [d setBool:p.showPanelCompute forKey:kPrefShowPanelCompute];
    [d setBool:p.showPanelNetwork forKey:kPrefShowPanelNetwork];
    [d setBool:p.showPanelPower forKey:kPrefShowPanelPower];
    [d setBool:p.showPanelBootSwitch forKey:kPrefShowPanelBootSwitch];
    [d setBool:p.expandAllDetails forKey:kPrefExpandAllDetails];
    [d setDouble:erhai_clamp_refresh_interval(p.refreshIntervalSec) forKey:kPrefRefreshIntervalSec];
}

static void limitedPowerCallback(void *context);
static void *kAppearanceKVOContext = &kAppearanceKVOContext;

@interface ErhaiStatusApp : NSObject <NSApplicationDelegate, NSPopoverDelegate, ErhaiStatusPopoverDelegate>
@property (nonatomic, strong) NSStatusItem *statusItem;
@property (nonatomic, strong) NSPopover *popover;
@property (nonatomic, strong) NSMenu *adminMenu;
@end

@implementation ErhaiStatusApp {
    ErhaiProfile *_profile;
    ErhaiMetricsCollector *_metrics;
    ErhaiMenuBarRenderer *_barRenderer;
    ErhaiStatusPopoverController *_popoverController;
    ErhaiUpdateController *_toolUpdater;
    ErhaiUpdateController *_platformUpdater;
    NSArray<ErhaiControl *> *_controls;
    NSMutableDictionary<NSString *, NSStatusItem *> *_controlItems;
    NSString *_toolVersion;
    NSString *_toolCommit;
    NSString *_platformVersion;
    NSString *_platformCommit;
    BOOL _snapshot;

    ErhaiStatusPrefs _prefs;
    NSString *_lastBarSignature;
    CALayer *_barContentLayer;
    ErhaiBarLayerState _barState;
    NSAppearanceName _lastAppearanceName;
    NSStatusBarButton *_observedButton;

    ErhaiCpuSample _cpu;
    ErhaiMemSample _mem;
    ErhaiNetSample _net;
    ErhaiMenuDetails _details;
    ErhaiPowerSample _power;
    NSProcessInfoThermalState _thermalState;

    double _cpuHistory[kErhaiSparklineCap];
    unsigned _cpuHistoryCount;
    double _rxHistory[kErhaiSparklineCap];
    double _txHistory[kErhaiSparklineCap];
    unsigned _netHistoryCount;

    BOOL _popoverOpen;
    BOOL _screenAsleep;
    BOOL _sessionActive;
    uint64_t _lastPopoverCloseTick;
    NSTimer *_launchOpenTimer;
    unsigned _launchOpenStepsLeft;
    NSTimer *_idleTimer;
    double _idleTimerInterval;
    NSTimer *_popoverTimer;
    CFRunLoopSourceRef _limitedPowerSource;

    NSMenuItem *_updateMenuItem;
    NSMenuItem *_toolUpdateMenuItem;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
    NSString *snapshotPath = [defaults stringForKey:@"SnapshotPath"];
    _snapshot = snapshotPath.length > 0;

    _profile = [ErhaiProfile load];
    _controls = ErhaiMakeControls(_profile, !_snapshot);
    // Registration domain: the code's defaults, then the profile's on top; "Reset" removes only the user's values.
    [defaults registerDefaults:codeDefaults(_controls)];
    [defaults registerDefaults:_profile.defaultPrefs];
    _prefs = loadStatusPrefs(defaults);

    NSDictionary *info = [NSBundle mainBundle].infoDictionary;
    _toolVersion = info[@"CFBundleShortVersionString"];
    _toolCommit = info[@"ErhaiStatusCommit"];
    NSString *platformVersion = nil, *platformCommit = nil;
    readPlatformVersion(_profile.platformVersionFile, &platformVersion, &platformCommit);
    _platformVersion = platformVersion;
    _platformCommit = platformCommit;

    _metrics = [[ErhaiMetricsCollector alloc] initWithProfile:_profile];
    _thermalState = [NSProcessInfo processInfo].thermalState;
    _power = [_metrics readPowerFull:YES];
    _popoverController = [[ErhaiStatusPopoverController alloc] initWithModel:[self panelModel] prefs:_prefs];
    _popoverController.delegate = self;
    __weak typeof(self) weakSelf = self;
    for (ErhaiControl *control in _controls) {
        control.onChange = ^{
            [weakSelf controlChanged];
        };
    }

    if (_snapshot) {
        [self runSnapshot:snapshotPath.stringByExpandingTildeInPath];
        return;
    }

    NSDictionary *session = CFBridgingRelease(CGSessionCopyCurrentDictionary());
    _sessionActive = session ? [session[(__bridge NSString *)kCGSessionOnConsoleKey] boolValue] : YES;
    _screenAsleep = CGDisplayIsAsleep(CGMainDisplayID());
    _barRenderer = [[ErhaiMenuBarRenderer alloc] initWithFastChargeMarker:_profile.fastChargeMarker];

    if (!_profile.managesApp) {
        _toolUpdater = [[ErhaiUpdateController alloc] initWithRepository:kToolRepository
                                                          currentVersion:_toolVersion
                                                                   title:@"ErhaiStatus"
                                                                    hint:L(@"changelog.toolHint")
                                                              upgradeURL:nil];
        _toolUpdater.onStateChange = ^{
            [weakSelf refreshUpdateState];
        };
    }
    if (_profile.platformGithub && _platformVersion) {
        _platformUpdater = [[ErhaiUpdateController alloc] initWithRepository:_profile.platformGithub
                                                              currentVersion:_platformVersion
                                                                       title:_profile.platformName ?: _profile.platformGithub
                                                                        hint:L(@"changelog.platformHint")
                                                                  upgradeURL:_profile.upgradeURL];
        _platformUpdater.onStateChange = ^{
            [weakSelf refreshUpdateState];
        };
    }

    [self buildStatusBarAndPopover];
    [self buildAdminMenu];
    [self rebuildControlItems];
    _popoverController.launchAtLogin = SMAppService.mainAppService.status == SMAppServiceStatusEnabled;

    NSNotificationCenter *ws = [NSWorkspace sharedWorkspace].notificationCenter;
    [ws addObserver:self selector:@selector(onScreenSleep:) name:NSWorkspaceScreensDidSleepNotification object:nil];
    [ws addObserver:self selector:@selector(onScreenWake:) name:NSWorkspaceScreensDidWakeNotification object:nil];
    [ws addObserver:self selector:@selector(onWillSleep:) name:NSWorkspaceWillSleepNotification object:nil];
    [ws addObserver:self selector:@selector(onDidWake:) name:NSWorkspaceDidWakeNotification object:nil];
    [ws addObserver:self selector:@selector(onSessionResign:) name:NSWorkspaceSessionDidResignActiveNotification object:nil];
    [ws addObserver:self selector:@selector(onSessionBecome:) name:NSWorkspaceSessionDidBecomeActiveNotification object:nil];
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(onThermalChange:)
                                                 name:NSProcessInfoThermalStateDidChangeNotification
                                               object:nil];
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(onScreenParametersChange:)
                                                 name:NSApplicationDidChangeScreenParametersNotification
                                               object:nil];

    // Baseline sample so the menu bar renders live metrics immediately.
    _cpu = [_metrics sampleCpu];
    _mem = [_metrics sampleMemory];
    _net = [_metrics sampleNetwork];
    _power = [_metrics readPowerFull:NO];
    [self pushNetSparklineSample];
    [self updateStatusBarImage];
    [self updateActiveSubscriptions];

    if ([defaults boolForKey:@"OpenMenuAtLaunch"]) {
        _launchOpenStepsLeft = 12;
        _launchOpenTimer = [NSTimer scheduledTimerWithTimeInterval:0.25
                                                            target:self
                                                          selector:@selector(stepLaunchOpenPopover:)
                                                          userInfo:nil
                                                           repeats:YES];
    }
}

- (ErhaiPanelModel *)panelModel {
    ErhaiPanelModel *m = [[ErhaiPanelModel alloc] init];
    m.deviceName = _metrics.machineName;
    m.deviceSymbol = _profile.deviceSymbol ?: (_power.valid && _power.batteryInstalled ? @"laptopcomputer"
                                                                                        : @"desktopcomputer");
    m.macOSLabel = shortMacOSVersion();
    m.platformVersion = _platformVersion;
    m.platformCommit = _platformCommit.length > 7 ? [_platformCommit substringToIndex:7] : _platformCommit;
    m.clusterNames = _metrics.clusterNames;
    m.gpuName = _metrics.gpuName;
    m.fastChargeMarker = _profile.fastChargeMarker;
    m.hasClusterFreq = _metrics.hasClusterFreq;
    m.hasCpuTemp = _metrics.hasCpuTemp;
    m.hasSpeedLimit = _metrics.hasSpeedLimit;
    m.hasBootSwitch = _profile.bootSwitch != nil;
    m.showsLaunchAtLogin = !_profile.managesApp;
    m.controls = _controls;
    return m;
}

- (NSString *)toolVersionLabel {
    if (_toolVersion) return [@"v" stringByAppendingString:_toolVersion];
    if (_toolCommit) return [NSString stringWithFormat:L(@"version.devCommit"), _toolCommit];
    return L(@"version.dev");
}

- (void)applicationWillTerminate:(NSNotification *)notification {
    (void)notification;
    [self stopAllTimersAndPowerSources];
    if (_observedButton) {
        [_observedButton removeObserver:self forKeyPath:@"effectiveAppearance" context:kAppearanceKVOContext];
        _observedButton = nil;
    }
    [[NSWorkspace sharedWorkspace].notificationCenter removeObserver:self];
    [[NSNotificationCenter defaultCenter] removeObserver:self];
}

#pragma mark - Snapshot

// Draws the panel into a PNG and quits: no status item, network, permission prompt or login item.
- (void)runSnapshot:(NSString *)path {
    NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
    (void)_popoverController.view;
    _popoverController.expandAllDetails = [defaults boolForKey:@"SnapshotExpanded"];
    _popoverController.customizeMode = [defaults boolForKey:@"SnapshotCustomize"];
    [self sampleAllForPanel];
    // CPU usage and network rates are differences between two samples.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        [self sampleAllForPanel];
        [self refreshPopoverBootSwitch];
        NSView *view = self->_popoverController.view;
        NSRect bounds = view.bounds;
        NSBitmapImageRep *panel = [view bitmapImageRepForCachingDisplayInRect:bounds];
        [view cacheDisplayInRect:bounds toBitmapImageRep:panel];
        NSBitmapImageRep *out = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                                                        pixelsWide:panel.pixelsWide
                                                                        pixelsHigh:panel.pixelsHigh
                                                                     bitsPerSample:8
                                                                   samplesPerPixel:4
                                                                          hasAlpha:YES
                                                                          isPlanar:NO
                                                                    colorSpaceName:NSDeviceRGBColorSpace
                                                                       bytesPerRow:0
                                                                      bitsPerPixel:0];
        out.size = bounds.size;
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:out];
        [NSApp.effectiveAppearance performAsCurrentDrawingAppearance:^{
            [[NSColor windowBackgroundColor] setFill];
            NSRectFill(bounds);
        }];
        [panel drawInRect:bounds];
        [NSGraphicsContext restoreGraphicsState];
        NSData *png = [out representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        if (![png writeToFile:path atomically:YES]) fprintf(stderr, "ErhaiStatus: cannot write %s\n", path.UTF8String);
        [NSApp terminate:nil];
    });
}

- (void)sampleAllForPanel {
    _cpu = [_metrics sampleCpu];
    _mem = [_metrics sampleMemory];
    _net = [_metrics sampleNetwork];
    _details = [_metrics sampleDetails:[_popoverController detailsNeeded] primaryInterface:_net.primaryInterface];
    _power = [_metrics readPowerFull:YES];
    _thermalState = [NSProcessInfo processInfo].thermalState;
    [self pushCpuSparklineSample];
    [self pushNetSparklineSample];
    [self refreshPopoverTelemetry];
}

#pragma mark - Status Items & Menus

- (void)buildStatusBarAndPopover {
    self.statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    NSStatusBarButton *btn = self.statusItem.button;
    btn.title = @"";
    btn.imagePosition = NSImageOnly;
    if (btn) {
        btn.wantsLayer = YES;
        _barContentLayer = [CALayer layer];
        _barContentLayer.contentsGravity = kCAGravityCenter;
        _barContentLayer.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
        _barContentLayer.frame = btn.bounds;
        [btn.layer addSublayer:_barContentLayer];
        [btn addObserver:self forKeyPath:@"effectiveAppearance" options:0 context:kAppearanceKVOContext];
        _observedButton = btn;
    }
    btn.target = self;
    btn.action = @selector(togglePopover:);
    [btn sendActionOn:(NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown)];

    self.popover = [[NSPopover alloc] init];
    self.popover.behavior = NSPopoverBehaviorTransient;
    self.popover.animates = YES;
    self.popover.delegate = self;
    self.popover.contentViewController = _popoverController;
    _popoverController.owningPopover = self.popover;
}

// The platform's update check and release notes as before; the app's own update only when it has one.
- (void)buildAdminMenu {
    self.adminMenu = [[NSMenu alloc] initWithTitle:@""];
    self.adminMenu.autoenablesItems = NO;

    if (_platformUpdater) {
        _updateMenuItem = [[NSMenuItem alloc] initWithTitle:L(@"update.check")
                                                     action:@selector(handleUpdateAction:)
                                              keyEquivalent:@""];
        _updateMenuItem.target = self;
        [self.adminMenu addItem:_updateMenuItem];
        NSMenuItem *changelog = [[NSMenuItem alloc] initWithTitle:L(@"update.changelog")
                                                           action:@selector(showChangelog:)
                                                    keyEquivalent:@""];
        changelog.target = self;
        [self.adminMenu addItem:changelog];
    }
    if (_toolUpdater) {
        _toolUpdateMenuItem = [[NSMenuItem alloc] initWithTitle:@""
                                                         action:@selector(showToolUpdate:)
                                                  keyEquivalent:@""];
        _toolUpdateMenuItem.target = self;
        _toolUpdateMenuItem.hidden = YES;
        [self.adminMenu addItem:_toolUpdateMenuItem];
    }
    NSMenuItem *customize = [[NSMenuItem alloc] initWithTitle:L(@"admin.customize")
                                                       action:@selector(openCustomizeFromMenu:)
                                                keyEquivalent:@""];
    customize.target = self;
    [self.adminMenu addItem:customize];
    NSMenuItem *about = [[NSMenuItem alloc] initWithTitle:L(@"about.menu") action:@selector(showAbout:) keyEquivalent:@""];
    about.target = self;
    [self.adminMenu addItem:about];
    [self.adminMenu addItem:[NSMenuItem separatorItem]];
    NSMenuItem *quit = [[NSMenuItem alloc] initWithTitle:L(@"app.quit") action:@selector(quitApp:) keyEquivalent:@"q"];
    quit.target = self;
    [self.adminMenu addItem:quit];
}

- (void)rebuildControlItems {
    if (!_controlItems) _controlItems = [NSMutableDictionary dictionary];
    NSUserDefaults *d = [NSUserDefaults standardUserDefaults];
    for (ErhaiControl *control in _controls) {
        BOOL wanted = [d boolForKey:ErhaiPrefControlInBar(control.identifier)];
        NSStatusItem *item = _controlItems[control.identifier];
        if (wanted && !item) {
            item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
            NSImage *img = [NSImage imageWithSystemSymbolName:control.symbol accessibilityDescription:control.label];
            img.template = YES;
            item.button.image = img;
            item.button.toolTip = control.label;
            item.button.target = control;
            item.button.action = @selector(toggle);
            _controlItems[control.identifier] = item;
        } else if (!wanted && item) {
            [[NSStatusBar systemStatusBar] removeStatusItem:item];
            [_controlItems removeObjectForKey:control.identifier];
        }
    }
    [self refreshControlItems];
}

// A control's own menu bar item is dimmed while the control is off, or not yet allowed.
- (void)refreshControlItems {
    for (ErhaiControl *control in _controls) {
        NSStatusItem *item = _controlItems[control.identifier];
        if (!item) continue;
        item.button.alphaValue = control.state == ErhaiControlOn ? 1.0 : 0.4;
    }
}

- (void)controlChanged {
    [_popoverController updateControls];
    [self refreshControlItems];
}

#pragma mark - Sparklines & Bar Image

- (void)pushCpuSparklineSample {
    if (!_cpu.valid) return;
    erhai_sparkline_push(_cpuHistory, kErhaiSparklineCap, &_cpuHistoryCount, erhai_clamp_percent(_cpu.totalPercent));
}

- (void)pushNetSparklineSample {
    if (!_net.valid) return;
    unsigned rxCount = _netHistoryCount;
    unsigned txCount = _netHistoryCount;
    erhai_sparkline_push(_rxHistory, kErhaiSparklineCap, &rxCount, (double)_net.rxBytesPerSec);
    erhai_sparkline_push(_txHistory, kErhaiSparklineCap, &txCount, (double)_net.txBytesPerSec);
    _netHistoryCount = rxCount;
}

- (void)observeValueForKeyPath:(NSString *)keyPath
                      ofObject:(id)object
                        change:(NSDictionary<NSKeyValueChangeKey, id> *)change
                       context:(void *)context {
    if (context == kAppearanceKVOContext) {
        __weak typeof(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            ErhaiStatusApp *strongSelf = weakSelf;
            if (!strongSelf || [strongSelf isSuspended]) return;
            [strongSelf updateStatusBarImage];
        });
        return;
    }
    [super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
}

- (void)onScreenParametersChange:(NSNotification *)notification {
    (void)notification;
    if ([self isSuspended]) return;
    [self updateStatusBarImage];
}

- (void)updateStatusBarImage {
    NSStatusBarButton *btn = self.statusItem.button;
    if (!btn || !_barContentLayer) return;

    NSString *sig = [_barRenderer signatureForPrefs:_prefs cpu:_cpu memory:_mem network:_net power:_power];
    NSAppearance *appearance = btn.effectiveAppearance ?: [NSAppearance currentDrawingAppearance];
    NSAppearanceName appearanceName = appearance.name ?: @"";
    CGFloat scale = btn.window.backingScaleFactor;
    if (scale < 1.0) scale = [NSScreen mainScreen].backingScaleFactor;
    if (scale < 1.0) scale = 1.0;

    if (!erhai_bar_should_render(&_barState,
                                 [sig isEqualToString:_lastBarSignature],
                                 [appearanceName isEqualToString:_lastAppearanceName],
                                 scale)) {
        return;
    }

    CGFloat newWidth = 0.0;
    CGImageRef cgImg = [_barRenderer createBarCGImageForPrefs:_prefs
                                                          cpu:_cpu
                                                       memory:_mem
                                                      network:_net
                                                        power:_power
                                                   appearance:appearance
                                                        scale:scale
                                                     outWidth:&newWidth];
    if (!cgImg) return;

    _lastBarSignature = sig;
    _lastAppearanceName = [appearanceName copy];

    if (erhai_bar_commit_needs_resize(&_barState, newWidth, scale)) {
        self.statusItem.length = newWidth;
    }

    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _barContentLayer.contentsScale = scale;
    _barContentLayer.contents = (__bridge id)cgImg;
    [CATransaction commit];
    CGImageRelease(cgImg);
}

- (void)refreshPopoverTelemetry {
    [_popoverController updateWithCpu:_cpu
                         cpuSparkline:_cpuHistory
                             cpuCount:_cpuHistoryCount
                               memory:_mem
                              details:_details
                              network:_net
                          rxSparkline:_rxHistory
                          txSparkline:_txHistory
                             netCount:_netHistoryCount
                                power:_power
                         thermalState:_thermalState];
}

- (void)refreshPopoverBootSwitch {
    ErhaiBootSwitchSpec *spec = _profile.bootSwitch;
    if (!spec || !_prefs.showPanelBootSwitch) return;
    NSString *pending = ErhaiBootPending(spec);
    NSString *pendingLabel = pending;
    for (ErhaiBootTarget *target in spec.targets) {
        if ([target.identifier isEqualToString:pending]) pendingLabel = target.label;
    }
    [_popoverController updateBootTargets:ErhaiBootTargetsPresent(spec) pendingLabel:pendingLabel];
}

- (void)refreshUpdateState {
    switch (_platformUpdater.state) {
        case ErhaiUpdateStateIdle:
            _updateMenuItem.title = L(@"update.check");
            _updateMenuItem.enabled = YES;
            break;
        case ErhaiUpdateStateChecking:
            _updateMenuItem.title = L(@"update.checking");
            _updateMenuItem.enabled = NO;
            break;
        case ErhaiUpdateStateUpToDate:
            _updateMenuItem.title = L(@"update.upToDate");
            _updateMenuItem.enabled = YES;
            break;
        case ErhaiUpdateStateAvailable:
            _updateMenuItem.title = [NSString stringWithFormat:L(@"update.available"),
                                     _platformUpdater.latestAvailableVersion ?: @""];
            _updateMenuItem.enabled = YES;
            break;
        case ErhaiUpdateStateFailed:
            _updateMenuItem.title = L(@"update.failed");
            _updateMenuItem.enabled = YES;
            break;
    }
    [_popoverController updatePlatformRelease:_platformUpdater.state
                                latestVersion:_platformUpdater.latestAvailableVersion];
    BOOL toolUpdate = _toolUpdater.state == ErhaiUpdateStateAvailable;
    _toolUpdateMenuItem.hidden = !toolUpdate;
    if (toolUpdate) {
        _toolUpdateMenuItem.title = [NSString stringWithFormat:L(@"update.to"), _toolUpdater.latestAvailableVersion];
    }
    [_popoverController setToolUpdateAvailable:toolUpdate];
}

#pragma mark - Timers, Power Sources, and Zero-Wakeup Sleep Lifecycle

- (BOOL)isSuspended {
    return _screenAsleep || !_sessionActive;
}

- (void)attachLimitedPowerSource {
    if (_limitedPowerSource) return;
    _limitedPowerSource = IOPSCreateLimitedPowerNotification(limitedPowerCallback, (__bridge void *)self);
    if (_limitedPowerSource) {
        CFRunLoopAddSource(CFRunLoopGetMain(), _limitedPowerSource, kCFRunLoopCommonModes);
    }
}

- (void)detachLimitedPowerSource {
    if (!_limitedPowerSource) return;
    CFRunLoopRemoveSource(CFRunLoopGetMain(), _limitedPowerSource, kCFRunLoopCommonModes);
    CFRelease(_limitedPowerSource);
    _limitedPowerSource = NULL;
}

- (void)stopAllTimersAndPowerSources {
    [_launchOpenTimer invalidate];
    _launchOpenTimer = nil;
    [_idleTimer invalidate];
    _idleTimer = nil;
    _idleTimerInterval = 0.0;
    [_popoverTimer invalidate];
    _popoverTimer = nil;
    [self detachLimitedPowerSource];
}

- (void)updateActiveSubscriptions {
    if ([self isSuspended]) {
        if (self.popover.shown) {
            [self.popover performClose:nil];
        }
        [self stopAllTimersAndPowerSources];
        return;
    }

    [self attachLimitedPowerSource];

    if (_popoverOpen) {
        [_idleTimer invalidate];
        _idleTimer = nil;
        _idleTimerInterval = 0.0;

        double baseIv = erhai_clamp_refresh_interval(_prefs.refreshIntervalSec);
        double openIv = baseIv < 1.0 ? baseIv : 1.0;
        if (!_popoverTimer) {
            _popoverTimer = [NSTimer timerWithTimeInterval:openIv
                                                    target:self
                                                  selector:@selector(tickPopoverOpen:)
                                                  userInfo:nil
                                                   repeats:YES];
            _popoverTimer.tolerance = 0.1 * openIv;
            [[NSRunLoop mainRunLoop] addTimer:_popoverTimer forMode:NSRunLoopCommonModes];
        }
        return;
    }

    [_popoverTimer invalidate];
    _popoverTimer = nil;

    BOOL showPowerInBar = _prefs.showPower && (_power.online || _prefs.showPowerOnBattery);
    BOOL needIdleTimer = _prefs.showCpu || _prefs.showMemory || _prefs.showBarNetwork || showPowerInBar;
    double desiredIv = erhai_clamp_refresh_interval(_prefs.refreshIntervalSec);

    if (needIdleTimer) {
        if (_idleTimer && fabs(_idleTimerInterval - desiredIv) > 0.05) {
            [_idleTimer invalidate];
            _idleTimer = nil;
        }
        if (!_idleTimer) {
            _idleTimerInterval = desiredIv;
            _idleTimer = [NSTimer timerWithTimeInterval:desiredIv
                                                 target:self
                                               selector:@selector(tickIdle:)
                                               userInfo:nil
                                                repeats:YES];
            _idleTimer.tolerance = 0.25 * desiredIv;
            [[NSRunLoop mainRunLoop] addTimer:_idleTimer forMode:NSDefaultRunLoopMode];
        }
    } else if (_idleTimer) {
        [_idleTimer invalidate];
        _idleTimer = nil;
        _idleTimerInterval = 0.0;
    }
}

- (void)onScreenSleep:(NSNotification *)n   { (void)n; _screenAsleep = YES; [self updateActiveSubscriptions]; }
- (void)onWillSleep:(NSNotification *)n     { (void)n; _screenAsleep = YES; [self updateActiveSubscriptions]; }
- (void)onScreenWake:(NSNotification *)n    { (void)n; _screenAsleep = NO; [self resumeAfterWake]; }
- (void)onDidWake:(NSNotification *)n       { (void)n; _screenAsleep = NO; [self resumeAfterWake]; }
- (void)onSessionResign:(NSNotification *)n { (void)n; _sessionActive = NO; [self updateActiveSubscriptions]; }
- (void)onSessionBecome:(NSNotification *)n { (void)n; _sessionActive = YES; [self resumeAfterWake]; }

- (void)resumeAfterWake {
    if ([self isSuspended]) return;
    _power = [_metrics readPowerFull:_popoverOpen];
    _cpu = [_metrics sampleCpu];
    _mem = [_metrics sampleMemory];
    _net = [_metrics sampleNetwork];
    [self pushCpuSparklineSample];
    [self pushNetSparklineSample];
    [self updateStatusBarImage];
    [self updateActiveSubscriptions];
    if (_popoverOpen) {
        _details = [_metrics sampleDetails:[_popoverController detailsNeeded] primaryInterface:_net.primaryInterface];
        [self refreshPopoverTelemetry];
        [self refreshPopoverBootSwitch];
    }
}

- (void)applyThermalStateChange {
    _thermalState = [NSProcessInfo processInfo].thermalState;
    if (_popoverOpen) {
        [self refreshPopoverTelemetry];
    }
}

- (void)onThermalChange:(NSNotification *)n {
    (void)n;
    // NSProcessInfoThermalStateDidChangeNotification may arrive on a background queue;
    // serialize ivar updates and AppKit view mutations onto the main queue.
    __weak typeof(self) weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
        [weakSelf applyThermalStateChange];
    });
}

- (void)handleLimitedPowerEvent {
    if ([self isSuspended]) return;
    _power = [_metrics readPowerFull:_popoverOpen];
    [self updateActiveSubscriptions];
    [self updateStatusBarImage];
    if (_popoverOpen) {
        [self refreshPopoverTelemetry];
    }
}

- (void)tickIdle:(NSTimer *)timer {
    (void)timer;
    if ([self isSuspended] || _popoverOpen) return;
    if (_prefs.showCpu) {
        _cpu = [_metrics sampleCpu];
        [self pushCpuSparklineSample];
    }
    if (_prefs.showMemory) {
        _mem = [_metrics sampleMemory];
    }
    if (_prefs.showBarNetwork) {
        _net = [_metrics sampleNetwork];
        [self pushNetSparklineSample];
    }
    if (_prefs.showPower && (_power.online || _prefs.showPowerOnBattery)) {
        _power = [_metrics readPowerFull:NO];
    }
    [self updateStatusBarImage];
}

- (void)tickPopoverOpen:(NSTimer *)timer {
    (void)timer;
    if (!_popoverOpen || [self isSuspended]) return;
    [self sampleAllForPanel];
    [self updateStatusBarImage];
}

#pragma mark - Popover Opening & NSPopoverDelegate

- (void)stepLaunchOpenPopover:(NSTimer *)timer {
    (void)timer;
    if (_launchOpenStepsLeft == 0) {
        [_launchOpenTimer invalidate];
        _launchOpenTimer = nil;
        return;
    }
    --_launchOpenStepsLeft;

    NSStatusBarButton *btn = self.statusItem.button;
    if ([self isSuspended] || !btn || !btn.window || !btn.window.screen || btn.bounds.size.width <= 0.0) {
        if (_launchOpenStepsLeft == 0) {
            [_launchOpenTimer invalidate];
            _launchOpenTimer = nil;
        }
        return;
    }

    [_launchOpenTimer invalidate];
    _launchOpenTimer = nil;
    self.popover.behavior = NSPopoverBehaviorApplicationDefined;
    self.popover.animates = NO;
    [NSApp activateIgnoringOtherApps:YES];
    if (!self.popover.shown) {
        [self.popover showRelativeToRect:btn.bounds ofView:btn preferredEdge:NSRectEdgeMinY];
    }
    self.popover.animates = YES;
}

- (void)togglePopover:(id)sender {
    (void)sender;
    NSStatusBarButton *btn = self.statusItem.button;
    if (!btn) return;

    self.popover.behavior = NSPopoverBehaviorTransient;

    NSEvent *ev = [NSApp currentEvent];
    BOOL isRightClick = ev && (ev.type == NSEventTypeRightMouseDown ||
                               ev.type == NSEventTypeRightMouseUp ||
                               ((ev.type == NSEventTypeLeftMouseDown || ev.type == NSEventTypeLeftMouseUp) &&
                                (ev.modifierFlags & NSEventModifierFlagControl)));
    if (isRightClick) {
        if (self.popover.shown) {
            [self.popover performClose:nil];
        }
        [self popoverRequestShowAdminMenuFromView:btn];
        return;
    }

    if (self.popover.shown) {
        [self.popover performClose:nil];
    } else {
        uint64_t nowTick = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
        if (_lastPopoverCloseTick > 0 && nowTick >= _lastPopoverCloseTick &&
            (nowTick - _lastPopoverCloseTick) < 150000000ULL) {
            return;
        }
        [NSApp activateIgnoringOtherApps:YES];
        [self.popover showRelativeToRect:btn.bounds ofView:btn preferredEdge:NSRectEdgeMinY];
    }
}

- (void)popoverWillShow:(NSNotification *)notification {
    (void)notification;
    _popoverOpen = YES;
    for (ErhaiControl *control in _controls) [control refresh];
    [self sampleAllForPanel];
    [self updateStatusBarImage];
    [self refreshPopoverBootSwitch];
    [self refreshUpdateState];
    [self updateActiveSubscriptions];
    [_toolUpdater checkIfDue];
    [_platformUpdater checkIfDue];
}

- (void)popoverDidClose:(NSNotification *)notification {
    (void)notification;
    _popoverOpen = NO;
    _lastPopoverCloseTick = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
    if (_popoverController.isCustomizeMode) {
        _popoverController.customizeMode = NO;
    }
    [self updateActiveSubscriptions];
}

#pragma mark - ErhaiStatusPopoverDelegate & Admin Actions

- (void)applyUpdatedPrefs:(ErhaiStatusPrefs)prefs {
    BOOL bootShown = !_prefs.showPanelBootSwitch && prefs.showPanelBootSwitch;
    _prefs = prefs;
    _prefs.refreshIntervalSec = erhai_clamp_refresh_interval(_prefs.refreshIntervalSec);

    if (_prefs.showCpu && !_cpu.valid) {
        _cpu = [_metrics sampleCpu];
        [self pushCpuSparklineSample];
    }
    if (_prefs.showMemory && !_mem.valid) {
        _mem = [_metrics sampleMemory];
    }
    if (_prefs.showBarNetwork && !_net.valid) {
        _net = [_metrics sampleNetwork];
        [self pushNetSparklineSample];
    }
    if (_prefs.showPower && (_power.online || _prefs.showPowerOnBattery)) {
        _power = [_metrics readPowerFull:_popoverOpen];
    }
    if (bootShown) [self refreshPopoverBootSwitch];

    _lastBarSignature = nil;
    [self updateStatusBarImage];
    [self updateActiveSubscriptions];
}

- (void)popoverDidUpdatePrefs:(ErhaiStatusPrefs)prefs {
    saveStatusPrefs([NSUserDefaults standardUserDefaults], prefs);
    [self applyUpdatedPrefs:prefs];
}

- (void)popoverDidResetDefaultPrefs {
    NSUserDefaults *d = [NSUserDefaults standardUserDefaults];
    for (NSString *key in codeDefaults(_controls)) [d removeObjectForKey:key];
    for (NSString *key in _profile.defaultPrefs) [d removeObjectForKey:key];
    ErhaiStatusPrefs defs = loadStatusPrefs(d);
    [_popoverController setPrefs:defs];
    [self applyUpdatedPrefs:defs];
    [self rebuildControlItems];
}

- (void)popoverDidChangeControlPlacement {
    [self rebuildControlItems];
    [_popoverController setPrefs:_prefs];
}

- (void)popoverRequestLaunchAtLogin:(BOOL)enabled {
    NSError *error = nil;
    BOOL ok = enabled ? [SMAppService.mainAppService registerAndReturnError:&error]
                      : [SMAppService.mainAppService unregisterAndReturnError:&error];
    if (!ok) NSLog(@"Launch at login: %@", error);
    _popoverController.launchAtLogin = SMAppService.mainAppService.status == SMAppServiceStatusEnabled;
}

// The author pill opens the platform's project when there is one, as it always has on the tablet.
- (void)popoverRequestOpenProjectURL {
    NSURL *url = [NSURL URLWithString:_profile.platformURL ?: kToolURL];
    if (url) [[NSWorkspace sharedWorkspace] openURL:url];
}

- (void)popoverRequestShowChangelog {
    if (!_platformUpdater) return;
    if (self.popover.shown) [self.popover performClose:nil];
    [_platformUpdater showChangelogPanel];
}

- (void)popoverRequestShowAdminMenuFromView:(NSView *)anchorView {
    [self refreshUpdateState];
    NSPoint pt = NSMakePoint(0.0, anchorView.bounds.size.height + 4.0);
    [self.adminMenu popUpMenuPositioningItem:nil atLocation:pt inView:anchorView];
}

- (void)showBootError:(NSString *)error {
    NSAlert *alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleWarning;
    alert.messageText = L(@"switch.errorTitle");
    alert.informativeText = error ?: @"";
    [NSApp activateIgnoringOtherApps:YES];
    [alert runModal];
}

- (void)popoverRequestBoot:(ErhaiBootTarget *)target {
    if (self.popover.shown) [self.popover performClose:nil];
    NSAlert *alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleInformational;
    alert.messageText = [NSString stringWithFormat:L(@"switch.confirmTitle"), target.label];
    alert.informativeText = L(@"switch.confirmBody");
    [alert addButtonWithTitle:L(@"switch.confirmButton")];
    [alert addButtonWithTitle:L(@"switch.cancelButton")];
    [NSApp activateIgnoringOtherApps:YES];
    if ([alert runModal] != NSAlertFirstButtonReturn) return;
    NSString *err = nil;
    if (!ErhaiBootRequest(_profile.bootSwitch, target.identifier, YES, &err)) [self showBootError:err];
}

- (void)popoverRequestCancelPendingBoot {
    NSString *err = nil;
    if (!ErhaiBootRequest(_profile.bootSwitch, _profile.bootSwitch.cancelValue, NO, &err)) {
        if (self.popover.shown) [self.popover performClose:nil];
        [self showBootError:err];
        return;
    }
    [self refreshPopoverBootSwitch];
}

- (void)openCustomizeFromMenu:(id)sender {
    (void)sender;
    NSStatusBarButton *btn = self.statusItem.button;
    if (!btn) return;
    _popoverController.customizeMode = YES;
    if (!self.popover.shown) {
        [NSApp activateIgnoringOtherApps:YES];
        [self.popover showRelativeToRect:btn.bounds ofView:btn preferredEdge:NSRectEdgeMinY];
    }
}

- (void)handleUpdateAction:(id)sender {
    (void)sender;
    if (_platformUpdater.state == ErhaiUpdateStateAvailable) {
        [self popoverRequestShowChangelog];
    } else {
        [_platformUpdater checkNow];
    }
}

- (void)showChangelog:(id)sender {
    (void)sender;
    [self popoverRequestShowChangelog];
}

- (void)showToolUpdate:(id)sender {
    (void)sender;
    if (self.popover.shown) [self.popover performClose:nil];
    [_toolUpdater showChangelogPanel];
}

- (void)showAbout:(id)sender {
    (void)sender;
    if (self.popover.shown) {
        [self.popover performClose:nil];
    }
    NSMutableParagraphStyle *center = [[NSMutableParagraphStyle alloc] init];
    center.alignment = NSTextAlignmentCenter;
    center.lineSpacing = 3.0;
    NSDictionary *base = @{
        NSFontAttributeName: [NSFont systemFontOfSize:11.5],
        NSForegroundColorAttributeName: [NSColor labelColor],
        NSParagraphStyleAttributeName: center,
    };
    NSMutableAttributedString *credits = [[NSMutableAttributedString alloc] init];
    void (^text)(NSString *) = ^(NSString *s) {
        [credits appendAttributedString:[[NSAttributedString alloc] initWithString:s attributes:base]];
    };
    void (^link)(NSString *, NSString *) = ^(NSString *s, NSString *url) {
        NSMutableDictionary *attrs = [base mutableCopy];
        NSURL *u = url ? [NSURL URLWithString:url] : nil;
        if (u) attrs[NSLinkAttributeName] = u;
        [credits appendAttributedString:[[NSAttributedString alloc] initWithString:s attributes:attrs]];
    };

    text([NSString stringWithFormat:@"%@\n%@\n", [NSString stringWithFormat:L(@"about.author"), kToolAuthor],
          L(@"about.license")]);
    text(L(@"about.project"));
    link([kToolURL substringFromIndex:8], kToolURL);
    text(@"\n\n");

    text([L(@"about.profile") stringByAppendingString:@"\n"]);
    if (!_profile.path) {
        text(L(@"cust.profile.generic"));
    } else {
        text([[NSString stringWithFormat:L(@"cust.profile.device"), _metrics.machineName,
               _profile.platformName ?: _profile.path] stringByAppendingString:@"\n"]);
        NSString *name = _profile.platformName ?: _profile.path;
        NSMutableArray *parts = [NSMutableArray arrayWithObject:name];
        if (_platformVersion) [parts addObject:_platformVersion];
        if (_platformCommit) [parts addObject:[NSString stringWithFormat:@"(%@)", _platformCommit]];
        text([[parts componentsJoinedByString:@" "] stringByAppendingString:@"\n"]);
        if (_profile.platformAuthor) {
            text([NSString stringWithFormat:L(@"about.author"), _profile.platformAuthor]);
            text(@"\n");
        }
        if (_profile.platformURL) {
            text(L(@"about.project"));
            link([_profile.platformURL stringByReplacingOccurrencesOfString:@"https://" withString:@""],
                 _profile.platformURL);
            text(@"\n");
        }
        if (_profile.noticesURL) {
            text(L(@"about.notices"));
            link(L(@"about.noticesLink"), _profile.noticesURL);
        }
    }

    NSMutableDictionary<NSAboutPanelOptionKey, id> *opts = [NSMutableDictionary dictionary];
    opts[NSAboutPanelOptionApplicationName] = @"ErhaiStatus";
    opts[NSAboutPanelOptionApplicationVersion] = [self toolVersionLabel];
    opts[NSAboutPanelOptionVersion] = @"";
    opts[NSAboutPanelOptionCredits] = credits;
    [NSApp activateIgnoringOtherApps:YES];
    [NSApp orderFrontStandardAboutPanelWithOptions:opts];
}

- (void)quitApp:(id)sender {
    (void)sender;
    [NSApp terminate:nil];
}

@end

static void limitedPowerCallback(void *context) {
    ErhaiStatusApp *app = (__bridge ErhaiStatusApp *)context;
    [app handleLimitedPowerEvent];
}

int main(void) {
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        ErhaiStatusApp *delegate = [[ErhaiStatusApp alloc] init];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
