// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "Profile.h"
#include <os/log.h>
#include <sys/sysctl.h>

NSString *const kErhaiSlotClusterFreq = @"cluster_freq";
NSString *const kErhaiSlotClusterMaxFreq = @"cluster_max_freq";
NSString *const kErhaiSlotClusterLimitFreq = @"cluster_limit_freq";
NSString *const kErhaiSlotCpuTemp = @"cpu_temp";
NSString *const kErhaiSlotCpuSpeedLimit = @"cpu_speed_limit";
NSString *const kErhaiSlotGpuName = @"gpu_name";
NSString *const kErhaiSlotGpuMaxFreq = @"gpu_max_freq";
NSString *const kErhaiSlotGpuLimitFreq = @"gpu_limit_freq";
NSString *const kErhaiSlotGpuIrq = @"gpu_irq";
NSString *const kErhaiSlotGpuTemp = @"gpu_temp";
NSString *const kErhaiSlotSkinTemp = @"skin_temp";
NSString *const kErhaiSlotRefreshRate = @"refresh_rate";
NSString *const kErhaiSlotBrightness = @"brightness";

enum { kMaxExpanded = 16 };

static os_log_t profileLog(void) {
    static os_log_t log;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ log = os_log_create("org.erhai.status", "profile"); });
    return log;
}

NSString *ErhaiLocalized(id value) {
    if ([value isKindOfClass:[NSString class]]) return value;
    if (![value isKindOfClass:[NSDictionary class]]) return nil;
    NSDictionary *byLanguage = value;
    NSArray *keys = [byLanguage.allKeys filteredArrayUsingPredicate:
                     [NSPredicate predicateWithBlock:^BOOL(id key, NSDictionary *b) {
        (void)b;
        return [key isKindOfClass:[NSString class]] && [byLanguage[key] isKindOfClass:[NSString class]];
    }]];
    NSString *best = [NSBundle preferredLocalizationsFromArray:keys forPreferences:nil].firstObject;
    return byLanguage[best ?: @"en"] ?: byLanguage[@"en"];
}

static void warnUnknown(NSDictionary *dict, NSArray<NSString *> *known, NSString *where) {
    for (id key in dict) {
        if (![known containsObject:key]) {
            os_log(profileLog(), "ignoring unknown key %{public}@ in %{public}@", [key description], where);
        }
    }
}

static NSString *stringValue(id v) {
    return [v isKindOfClass:[NSString class]] && [v length] > 0 ? v : nil;
}

// A 32-bit OSNumber holding a negative value arrives zero-extended.
static BOOL numberFromCF(CFTypeRef v, double *out) {
    if (!v) return NO;
    CFTypeID type = CFGetTypeID(v);
    if (type == CFNumberGetTypeID()) {
        if (CFNumberIsFloatType(v)) return CFNumberGetValue(v, kCFNumberDoubleType, out);
        int64_t n = 0;
        if (!CFNumberGetValue(v, kCFNumberSInt64Type, &n)) return NO;
        if (n > INT32_MAX && n <= UINT32_MAX) n = (int32_t)(uint32_t)n;
        *out = (double)n;
        return YES;
    }
    if (type == CFBooleanGetTypeID()) {
        *out = CFBooleanGetValue(v) ? 1.0 : 0.0;
        return YES;
    }
    // A display parameter (IODisplayParameters member): min, max and value, read as a percentage.
    if (type == CFDictionaryGetTypeID()) {
        double value = 0, max = 0, min = 0;
        if (!numberFromCF(CFDictionaryGetValue(v, CFSTR("value")), &value) ||
            !numberFromCF(CFDictionaryGetValue(v, CFSTR("max")), &max)) return NO;
        numberFromCF(CFDictionaryGetValue(v, CFSTR("min")), &min);
        if (max <= min) return NO;
        *out = 100.0 * (value - min) / (max - min);
        return YES;
    }
    return NO;
}

static NSString *stringFromCF(CFTypeRef v) {
    if (!v) return nil;
    if (CFGetTypeID(v) == CFStringGetTypeID()) return [(__bridge NSString *)v copy];
    if (CFGetTypeID(v) == CFDataGetTypeID()) {
        NSData *data = (__bridge NSData *)v;
        NSString *s = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        return [s stringByTrimmingCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@"\0"]];
    }
    return nil;
}

@implementation ErhaiService {
    io_service_t _service;
}

- (instancetype)initWithClass:(NSString *)className {
    self = [super init];
    if (self) _className = [className copy];
    return self;
}

- (void)dealloc {
    if (_service) IOObjectRelease(_service);
}

- (io_service_t)service {
    if (!_service) {
        _service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(_className.UTF8String));
    }
    return _service;
}

@end

typedef NS_ENUM(uint8_t, ErhaiSourceKind) {
    ErhaiSourceLiteral,
    ErhaiSourceSysctl,
    ErhaiSourceIOKit,
};

@implementation ErhaiSource {
    ErhaiSourceKind _kind;
    double _scale;
    id _literal;
    NSString *_sysctlName;
    int _mib[CTL_MAXNAME];
    size_t _mibLength;
    ErhaiService *_service;
    NSArray<NSString *> *_template;
    NSArray<NSArray<NSString *> *> *_paths;
}

+ (instancetype)sourceFrom:(id)spec services:(NSMutableDictionary<NSString *, ErhaiService *> *)services
                     where:(NSString *)where {
    ErhaiSource *s = [[ErhaiSource alloc] init];
    s->_scale = 1.0;
    if ([spec isKindOfClass:[NSString class]] || [spec isKindOfClass:[NSNumber class]]) {
        s->_kind = ErhaiSourceLiteral;
        s->_literal = spec;
        return s;
    }
    if (![spec isKindOfClass:[NSDictionary class]]) return nil;
    warnUnknown(spec, @[@"sysctl", @"iokit", @"key", @"scale"], where);
    if ([spec[@"scale"] isKindOfClass:[NSNumber class]]) s->_scale = [spec[@"scale"] doubleValue];
    NSString *sysctlName = stringValue(spec[@"sysctl"]);
    NSString *className = stringValue(spec[@"iokit"]);
    NSString *key = stringValue(spec[@"key"]);
    if (sysctlName) {
        s->_kind = ErhaiSourceSysctl;
        s->_sysctlName = sysctlName;
        return s;
    }
    if (className && key) {
        s->_kind = ErhaiSourceIOKit;
        ErhaiService *service = services[className];
        if (!service) {
            service = [[ErhaiService alloc] initWithClass:className];
            services[className] = service;
        }
        s->_service = service;
        s->_template = [key componentsSeparatedByString:@"/"];
        return s;
    }
    os_log(profileLog(), "ignoring %{public}@: neither a sysctl nor an iokit class and key", where);
    return nil;
}

- (BOOL)resolve {
    switch (_kind) {
        case ErhaiSourceLiteral:
            return YES;
        case ErhaiSourceSysctl:
            if (_mibLength == 0) {
                size_t length = CTL_MAXNAME;
                if (sysctlnametomib(_sysctlName.UTF8String, _mib, &length) != 0) return NO;
                _mibLength = length;
            }
            return YES;
        case ErhaiSourceIOKit:
            if (_paths) return YES;
            io_service_t svc = _service.service;
            if (!svc) return NO;
            BOOL indexed = NO;
            for (NSString *part in _template) indexed |= [part containsString:@"{i}"];
            NSMutableArray *paths = [NSMutableArray array];
            for (NSUInteger i = 0; i < (indexed ? kMaxExpanded : 1); ++i) {
                NSMutableArray *path = [NSMutableArray arrayWithCapacity:_template.count];
                NSString *index = [NSString stringWithFormat:@"%lu", (unsigned long)i];
                for (NSString *part in _template) {
                    [path addObject:[part stringByReplacingOccurrencesOfString:@"{i}" withString:index]];
                }
                if (indexed) {
                    CFTypeRef probe = IORegistryEntryCreateCFProperty(svc, (__bridge CFStringRef)path[0],
                                                                      kCFAllocatorDefault, 0);
                    if (!probe) break;
                    CFRelease(probe);
                }
                [paths addObject:[path copy]];
            }
            _paths = [paths copy];
            return YES;
    }
    return NO;
}

- (NSUInteger)count {
    if (![self resolve]) return 0;
    return _kind == ErhaiSourceIOKit ? _paths.count : 1;
}

- (BOOL)read:(double *)value {
    return [self read:value at:0];
}

- (CFTypeRef)copyLeafAt:(NSUInteger)index CF_RETURNS_RETAINED {
    NSArray<NSString *> *path = _paths[index];
    CFTypeRef root = IORegistryEntryCreateCFProperty(_service.service, (__bridge CFStringRef)path[0],
                                                     kCFAllocatorDefault, 0);
    CFTypeRef leaf = root;
    for (NSUInteger i = 1; leaf && i < path.count; ++i) {
        leaf = CFGetTypeID(leaf) == CFDictionaryGetTypeID()
            ? CFDictionaryGetValue(leaf, (__bridge CFStringRef)path[i]) : NULL;
    }
    if (leaf) CFRetain(leaf);
    if (root) CFRelease(root);
    return leaf;
}

- (BOOL)read:(double *)value at:(NSUInteger)index {
    if (![self resolve]) return NO;
    double v = 0;
    switch (_kind) {
        case ErhaiSourceLiteral:
            if (index > 0 || ![_literal isKindOfClass:[NSNumber class]]) return NO;
            v = [_literal doubleValue];
            break;
        case ErhaiSourceSysctl: {
            if (index > 0) return NO;
            int64_t buf = 0;
            size_t size = sizeof(buf);
            if (sysctl(_mib, (u_int)_mibLength, &buf, &size, NULL, 0) != 0) return NO;
            if (size == sizeof(int32_t)) v = (double)*(int32_t *)&buf;
            else if (size == sizeof(int64_t)) v = (double)buf;
            else return NO;
            break;
        }
        case ErhaiSourceIOKit: {
            if (index >= _paths.count) return NO;
            CFTypeRef leaf = [self copyLeafAt:index];
            BOOL ok = numberFromCF(leaf, &v);
            if (leaf) CFRelease(leaf);
            if (!ok) return NO;
            break;
        }
    }
    *value = v * _scale;
    return YES;
}

- (NSString *)string {
    if (_kind == ErhaiSourceLiteral) return stringValue(_literal);
    if (_kind != ErhaiSourceIOKit || ![self resolve] || _paths.count == 0) return nil;
    CFTypeRef leaf = [self copyLeafAt:0];
    NSString *s = stringFromCF(leaf);
    if (leaf) CFRelease(leaf);
    return s.length > 0 ? s : nil;
}

@end

@interface ErhaiControlSpec ()
@property (nonatomic, copy) NSString *identifier, *label, *symbol, *domain, *key;
@property (nonatomic) BOOL invert;
@property (nonatomic, copy, nullable) NSString *notify;
@end

@implementation ErhaiControlSpec
@end

@interface ErhaiBootTarget ()
@property (nonatomic, copy) NSString *identifier, *label;
@property (nonatomic, copy, nullable) NSString *presentKey;
@property (nonatomic, copy) NSString *symbol;
@property (nonatomic) BOOL button;
@end

@implementation ErhaiBootTarget
@end

@interface ErhaiBootSwitchSpec ()
@property (nonatomic) ErhaiService *service;
@property (nonatomic, copy) NSString *requestKey, *pendingKey, *cancelValue;
@property (nonatomic, copy) NSArray<ErhaiBootTarget *> *targets;
@end

@implementation ErhaiBootSwitchSpec
@end

@implementation ErhaiProfile {
    NSDictionary<NSString *, ErhaiSource *> *_sources;
}

// -ProfilePath alone when given, so a profile can be tried, or the generic path taken with /dev/null.
static NSArray<NSString *> *profileCandidates(void) {
    NSString *argument = [[NSUserDefaults standardUserDefaults] stringForKey:@"ProfilePath"];
    if (argument) return @[argument.stringByExpandingTildeInPath];
    NSMutableArray *paths = [NSMutableArray array];
    for (NSString *base in @[NSHomeDirectory(), @"/"]) {
        [paths addObject:[base stringByAppendingPathComponent:@"Library/Application Support/ErhaiStatus/profile.json5"]];
    }
    return paths;
}

+ (instancetype)load {
    for (NSString *path in profileCandidates()) {
        NSData *data = [NSData dataWithContentsOfFile:path];
        if (!data) continue;
        NSError *error = nil;
        id root = [NSJSONSerialization JSONObjectWithData:data options:NSJSONReadingJSON5Allowed error:&error];
        if (![root isKindOfClass:[NSDictionary class]] || ![root[@"schema"] isEqual:@1]) {
            os_log_error(profileLog(), "ignoring %{public}@: not a schema 1 profile (%{public}@)", path,
                         error.localizedDescription ?: @"");
            continue;
        }
        return [[ErhaiProfile alloc] initWithDictionary:root path:path];
    }
    return [[ErhaiProfile alloc] initWithDictionary:@{} path:nil];
}

- (instancetype)initWithDictionary:(NSDictionary *)root path:(NSString *)path {
    self = [super init];
    if (!self) return nil;
    _path = [path copy];
    warnUnknown(root, @[@"schema", @"device", @"platform", @"hardware", @"controls", @"boot_switch",
                        @"default_prefs"], @"the profile");

    NSDictionary *device = [root[@"device"] isKindOfClass:[NSDictionary class]] ? root[@"device"] : @{};
    warnUnknown(device, @[@"symbol"], @"device");
    _deviceSymbol = stringValue(device[@"symbol"]);

    NSDictionary *platform = [root[@"platform"] isKindOfClass:[NSDictionary class]] ? root[@"platform"] : @{};
    warnUnknown(platform, @[@"name", @"author", @"url", @"github", @"version_file", @"notices_url", @"upgrade_url",
                            @"manages_app"], @"platform");
    _platformName = stringValue(platform[@"name"]);
    _platformAuthor = stringValue(platform[@"author"]);
    _platformURL = stringValue(platform[@"url"]);
    _platformGithub = stringValue(platform[@"github"]);
    _platformVersionFile = stringValue(platform[@"version_file"]);
    _noticesURL = ErhaiLocalized(platform[@"notices_url"]);
    _upgradeURL = ErhaiLocalized(platform[@"upgrade_url"]);
    _managesApp = [platform[@"manages_app"] isEqual:@YES];

    NSMutableDictionary<NSString *, ErhaiService *> *services = [NSMutableDictionary dictionary];
    NSDictionary *hardware = [root[@"hardware"] isKindOfClass:[NSDictionary class]] ? root[@"hardware"] : @{};
    NSArray *slots = @[kErhaiSlotClusterFreq, kErhaiSlotClusterMaxFreq, kErhaiSlotClusterLimitFreq, kErhaiSlotCpuTemp,
                       kErhaiSlotCpuSpeedLimit, kErhaiSlotGpuName, kErhaiSlotGpuMaxFreq, kErhaiSlotGpuLimitFreq, kErhaiSlotGpuIrq,
                       kErhaiSlotGpuTemp, kErhaiSlotSkinTemp,
                       kErhaiSlotRefreshRate, kErhaiSlotBrightness];
    warnUnknown(hardware, [slots arrayByAddingObjectsFromArray:@[@"cluster_names", @"network_classes",
                                                                  @"fast_charge"]], @"hardware");
    NSMutableDictionary *sources = [NSMutableDictionary dictionary];
    for (NSString *slot in slots) {
        if (!hardware[slot]) continue;
        ErhaiSource *source = [ErhaiSource sourceFrom:hardware[slot] services:services where:slot];
        if (source) sources[slot] = source;
    }
    _sources = [sources copy];

    id names = hardware[@"cluster_names"];
    if ([names isKindOfClass:[NSDictionary class]]) {
        NSMutableDictionary *lists = [NSMutableDictionary dictionary];
        for (NSString *lang in names) {
            if ([names[lang] isKindOfClass:[NSArray class]]) lists[lang] = [names[lang] componentsJoinedByString:@"\n"];
        }
        names = [ErhaiLocalized(lists) componentsSeparatedByString:@"\n"];
    }
    _clusterNames = [names isKindOfClass:[NSArray class]] ? [names copy] : @[];
    NSMutableDictionary *classes = [NSMutableDictionary dictionary];
    if ([hardware[@"network_classes"] isKindOfClass:[NSDictionary class]]) {
        [hardware[@"network_classes"] enumerateKeysAndObjectsUsingBlock:^(id cls, id kind, BOOL *stop) {
            (void)stop;
            if ([cls isKindOfClass:[NSString class]] && stringValue(kind)) classes[cls] = kind;
        }];
    }
    _networkClasses = [classes copy];
    _fastChargeMarker = stringValue(hardware[@"fast_charge"]);

    NSMutableArray *controls = [NSMutableArray array];
    for (NSDictionary *c in [root[@"controls"] isKindOfClass:[NSArray class]] ? root[@"controls"] : @[]) {
        if (![c isKindOfClass:[NSDictionary class]]) continue;
        warnUnknown(c, @[@"id", @"kind", @"label", @"symbol", @"domain", @"key", @"invert", @"notify"], @"a control");
        ErhaiControlSpec *spec = [[ErhaiControlSpec alloc] init];
        NSString *identifier = stringValue(c[@"id"]);
        NSString *label = ErhaiLocalized(c[@"label"]);
        NSString *domain = stringValue(c[@"domain"]);
        NSString *key = stringValue(c[@"key"]);
        if (![c[@"kind"] isEqual:@"preference-toggle"] || !identifier || !label || !domain || !key) {
            os_log(profileLog(), "ignoring control %{public}@: not a complete preference-toggle", identifier ?: @"?");
            continue;
        }
        spec.identifier = identifier;
        spec.label = label;
        spec.symbol = stringValue(c[@"symbol"]) ?: @"switch.2";
        spec.domain = domain;
        spec.key = key;
        spec.invert = [c[@"invert"] isEqual:@YES];
        spec.notify = stringValue(c[@"notify"]);
        [controls addObject:spec];
    }
    _controls = [controls copy];

    NSDictionary *boot = [root[@"boot_switch"] isKindOfClass:[NSDictionary class]] ? root[@"boot_switch"] : nil;
    if (boot) {
        warnUnknown(boot, @[@"iokit", @"request", @"pending", @"cancel_value", @"targets"], @"boot_switch");
        NSMutableArray *targets = [NSMutableArray array];
        for (NSDictionary *t in [boot[@"targets"] isKindOfClass:[NSArray class]] ? boot[@"targets"] : @[]) {
            if (![t isKindOfClass:[NSDictionary class]] || !stringValue(t[@"id"])) continue;
            warnUnknown(t, @[@"id", @"label", @"present", @"symbol", @"button"], @"a boot target");
            ErhaiBootTarget *target = [[ErhaiBootTarget alloc] init];
            target.identifier = t[@"id"];
            target.label = ErhaiLocalized(t[@"label"]) ?: t[@"id"];
            target.presentKey = stringValue(t[@"present"]);
            target.symbol = stringValue(t[@"symbol"]) ?: @"arrow.clockwise.circle";
            target.button = ![t[@"button"] isEqual:@NO];
            [targets addObject:target];
        }
        NSString *cls = stringValue(boot[@"iokit"]);
        NSString *request = stringValue(boot[@"request"]);
        NSString *pending = stringValue(boot[@"pending"]);
        NSString *cancel = stringValue(boot[@"cancel_value"]);
        if (cls && request && pending && cancel && targets.count > 0) {
            ErhaiBootSwitchSpec *spec = [[ErhaiBootSwitchSpec alloc] init];
            spec.service = services[cls] ?: [[ErhaiService alloc] initWithClass:cls];
            spec.requestKey = request;
            spec.pendingKey = pending;
            spec.cancelValue = cancel;
            spec.targets = [targets copy];
            _bootSwitch = spec;
        } else {
            os_log(profileLog(), "ignoring boot_switch: it needs iokit, request, pending, cancel_value and targets");
        }
    }

    _defaultPrefs = [root[@"default_prefs"] isKindOfClass:[NSDictionary class]] ? [root[@"default_prefs"] copy] : @{};
    return self;
}

- (ErhaiSource *)source:(NSString *)slot {
    return _sources[slot];
}

@end
