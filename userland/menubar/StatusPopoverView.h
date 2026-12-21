// SPDX-License-Identifier: BSD-2-Clause-Patent
// Apple Control Center–style Bento popover view controller for ErhaiStatus: Dashboard Mode with Progressive
// Disclosure ("Expand All Parameters"), quick controls, the boot switch and inline Customize Mode.
#import <AppKit/AppKit.h>
#import "Controls.h"
#import "Profile.h"
#import "StatusFormat.h"
#import "StatusPrefs.h"
#import "SystemMetrics.h"
#import "UpdateChecker.h"

NS_ASSUME_NONNULL_BEGIN

// What the panel shows that does not change while the app runs.
@interface ErhaiPanelModel : NSObject
@property (nonatomic, copy) NSString *deviceName;
@property (nonatomic, copy) NSString *deviceSymbol;
@property (nonatomic, copy) NSString *macOSLabel;
@property (nonatomic, copy, nullable) NSString *platformVersion;
@property (nonatomic, copy, nullable) NSString *platformCommit;
@property (nonatomic, copy) NSArray<NSString *> *clusterNames;
@property (nonatomic, copy, nullable) NSString *gpuName;
@property (nonatomic, copy, nullable) NSString *fastChargeMarker;
@property (nonatomic) BOOL hasClusterFreq;
@property (nonatomic) BOOL hasCpuTemp;
@property (nonatomic) BOOL hasSpeedLimit;
@property (nonatomic) BOOL hasBootSwitch;
@property (nonatomic) BOOL showsLaunchAtLogin;
@property (nonatomic, copy) NSArray<ErhaiControl *> *controls;
@end

@protocol ErhaiStatusPopoverDelegate <NSObject>
- (void)popoverDidUpdatePrefs:(ErhaiStatusPrefs)prefs;
- (void)popoverDidResetDefaultPrefs;
- (void)popoverDidChangeControlPlacement;
- (void)popoverRequestLaunchAtLogin:(BOOL)enabled;
- (void)popoverRequestOpenProjectURL;
- (void)popoverRequestShowChangelog;
- (void)popoverRequestShowAdminMenuFromView:(NSView *)anchorView;
- (void)popoverRequestBoot:(ErhaiBootTarget *)target;
- (void)popoverRequestCancelPendingBoot;
@end

@interface ErhaiStatusPopoverController : NSViewController

@property (nonatomic, weak, nullable) id<ErhaiStatusPopoverDelegate> delegate;
@property (nonatomic, weak, nullable) NSPopover *owningPopover;
@property (nonatomic, assign, getter=isCustomizeMode) BOOL customizeMode;
@property (nonatomic, assign) BOOL expandAllDetails;
@property (nonatomic, assign) BOOL launchAtLogin;

- (instancetype)initWithModel:(ErhaiPanelModel *)model prefs:(ErhaiStatusPrefs)prefs;

- (void)setPrefs:(ErhaiStatusPrefs)prefs;

// What the visible cards need from a details sample.
- (ErhaiDetail)detailsNeeded;

- (void)updateWithCpu:(ErhaiCpuSample)cpu
         cpuSparkline:(const double *)cpuHistory
             cpuCount:(unsigned)cpuCount
               memory:(ErhaiMemSample)mem
              details:(ErhaiMenuDetails)details
              network:(ErhaiNetSample)net
          rxSparkline:(const double *)rxHistory
          txSparkline:(const double *)txHistory
             netCount:(unsigned)netCount
                power:(ErhaiPowerSample)power
         thermalState:(NSProcessInfoThermalState)thermalState;

- (void)updateControls;

- (void)updateBootTargets:(NSArray<ErhaiBootTarget *> *)targets pendingLabel:(nullable NSString *)pendingLabel;

// A newer release of the platform shows on the version pill; of the app, as a dot on the More button.
- (void)updatePlatformRelease:(ErhaiUpdateState)state latestVersion:(nullable NSString *)latestVersion;
- (void)setToolUpdateAvailable:(BOOL)available;

@end

NS_ASSUME_NONNULL_END
