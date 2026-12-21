// SPDX-License-Identifier: BSD-2-Clause-Patent
// The device profile: an optional JSON5 file, parsed once at launch, that adds device names, data sources,
// controls and a boot switch to what every Mac has.
#import <Foundation/Foundation.h>
#include <IOKit/IOKitLib.h>

NS_ASSUME_NONNULL_BEGIN

// The first service of an IOKit class, looked up until it is found and then kept.
@interface ErhaiService : NSObject
@property (nonatomic, readonly, copy) NSString *className;
- (io_service_t)service;
@end

// A number or string from a sysctl, an IORegistry property or a literal. An IORegistry key may name nested dictionary
// members with "/" and may hold "{i}", which expands to every index from 0 that the service has.
@interface ErhaiSource : NSObject
- (NSUInteger)count;
- (BOOL)read:(double *)value;
- (BOOL)read:(double *)value at:(NSUInteger)index;
- (nullable NSString *)string;
@end

@interface ErhaiControlSpec : NSObject
@property (nonatomic, readonly, copy) NSString *identifier;
@property (nonatomic, readonly, copy) NSString *label;
@property (nonatomic, readonly, copy) NSString *symbol;
@property (nonatomic, readonly, copy) NSString *domain;
@property (nonatomic, readonly, copy) NSString *key;
@property (nonatomic, readonly) BOOL invert;
@property (nonatomic, readonly, copy, nullable) NSString *notify;
@end

@interface ErhaiBootTarget : NSObject
@property (nonatomic, readonly, copy) NSString *identifier;
@property (nonatomic, readonly, copy) NSString *label;
@property (nonatomic, readonly, copy, nullable) NSString *presentKey;
@property (nonatomic, readonly, copy) NSString *symbol;
// NO for a target that only names a pending request made elsewhere, such as the boot menu.
@property (nonatomic, readonly) BOOL button;
@end

@interface ErhaiBootSwitchSpec : NSObject
@property (nonatomic, readonly) ErhaiService *service;
@property (nonatomic, readonly, copy) NSString *requestKey;
@property (nonatomic, readonly, copy) NSString *pendingKey;
@property (nonatomic, readonly, copy) NSString *cancelValue;
@property (nonatomic, readonly, copy) NSArray<ErhaiBootTarget *> *targets;
@end

// Hardware slots, named by what the panel shows. Frequencies are in MHz, temperatures in °C, limits and brightness in %.
extern NSString *const kErhaiSlotClusterFreq;
extern NSString *const kErhaiSlotClusterMaxFreq;
extern NSString *const kErhaiSlotClusterLimitFreq;
extern NSString *const kErhaiSlotCpuTemp;
extern NSString *const kErhaiSlotCpuSpeedLimit;
extern NSString *const kErhaiSlotGpuName;
extern NSString *const kErhaiSlotGpuMaxFreq;
extern NSString *const kErhaiSlotGpuLimitFreq;
extern NSString *const kErhaiSlotGpuIrq;
extern NSString *const kErhaiSlotGpuTemp;
extern NSString *const kErhaiSlotSkinTemp;
extern NSString *const kErhaiSlotRefreshRate;
extern NSString *const kErhaiSlotBrightness;

@interface ErhaiProfile : NSObject

// -ProfilePath alone if given; otherwise ~/Library/Application Support/ErhaiStatus/profile.json5, then the same under
// /Library.
+ (instancetype)load;

@property (nonatomic, readonly, copy, nullable) NSString *path;
@property (nonatomic, readonly, copy, nullable) NSString *deviceSymbol;

@property (nonatomic, readonly, copy, nullable) NSString *platformName;
@property (nonatomic, readonly, copy, nullable) NSString *platformAuthor;
@property (nonatomic, readonly, copy, nullable) NSString *platformURL;
@property (nonatomic, readonly, copy, nullable) NSString *platformGithub;
@property (nonatomic, readonly, copy, nullable) NSString *platformVersionFile;
@property (nonatomic, readonly, copy, nullable) NSString *noticesURL;
@property (nonatomic, readonly, copy, nullable) NSString *upgradeURL;
@property (nonatomic, readonly) BOOL managesApp;

@property (nonatomic, readonly, copy) NSArray<NSString *> *clusterNames;
// IOKit class of a network controller -> "wifi", "ethernet", "usb" or "cellular".
@property (nonatomic, readonly, copy) NSDictionary<NSString *, NSString *> *networkClasses;
@property (nonatomic, readonly, copy, nullable) NSString *fastChargeMarker;
@property (nonatomic, readonly, copy) NSArray<ErhaiControlSpec *> *controls;
@property (nonatomic, readonly, nullable) ErhaiBootSwitchSpec *bootSwitch;
@property (nonatomic, readonly, copy) NSDictionary<NSString *, id> *defaultPrefs;

- (nullable ErhaiSource *)source:(NSString *)slot;

@end

// A string, or a dictionary of strings by language, in the user's preferred language with "en" as the fallback.
NSString *_Nullable ErhaiLocalized(id _Nullable value);

NS_ASSUME_NONNULL_END
