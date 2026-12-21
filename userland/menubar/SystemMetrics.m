// SPDX-License-Identifier: BSD-2-Clause-Patent
// System metrics collector for ErhaiStatus.
// The menu bar reads Mach host counters, 64-bit NET_RT_IFLIST2 byte counters and AppleSmartBattery; the panel's
// details are read only while it shows them.
#import "SystemMetrics.h"
#import "StatusFormat.h"
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/route.h>
#include <netinet/in.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <time.h>

enum { kErhaiMaxTrackedIfs = 24 };

typedef struct {
    uint16_t index;
    char name[16];
    uint64_t ibytes;
    uint64_t obytes;
} ErhaiIfCounter;

typedef struct {
    uint16_t index;
    char name[16];
    ErhaiNetLinkKind kind;
} ErhaiIfKind;

static BOOL readSysctlU64(const char *name, uint64_t *out) {
    size_t sz = sizeof(*out);
    return sysctlbyname(name, out, &sz, NULL, 0) == 0 && sz == sizeof(*out);
}

static BOOL readSysctlInt(const char *name, int *out) {
    size_t sz = sizeof(*out);
    return sysctlbyname(name, out, &sz, NULL, 0) == 0 && sz == sizeof(*out);
}

static NSString *readSysctlString(const char *name) {
    char buf[64] = "";
    size_t sz = sizeof(buf) - 1;
    if (sysctlbyname(name, buf, &sz, NULL, 0) != 0 || buf[0] == '\0') return nil;
    return [NSString stringWithUTF8String:buf];
}

static BOOL cfReadInt64(CFDictionaryRef dict, CFStringRef key, int64_t *out) {
    if (!dict) return NO;
    CFTypeRef v = CFDictionaryGetValue(dict, key);
    if (!v || CFGetTypeID(v) != CFNumberGetTypeID()) return NO;
    return CFNumberGetValue((CFNumberRef)v, kCFNumberSInt64Type, out) ? YES : NO;
}

static BOOL cfReadBool(CFTypeRef v, BOOL *out) {
    if (!v) return NO;
    if (CFGetTypeID(v) == CFBooleanGetTypeID()) {
        *out = CFBooleanGetValue((CFBooleanRef)v) ? YES : NO;
        return YES;
    }
    if (CFGetTypeID(v) == CFNumberGetTypeID()) {
        int64_t n = 0;
        if (CFNumberGetValue((CFNumberRef)v, kCFNumberSInt64Type, &n)) {
            *out = n != 0;
            return YES;
        }
    }
    return NO;
}

static BOOL regReadInt64(io_service_t svc, CFStringRef key, int64_t *out) {
    CFTypeRef v = IORegistryEntryCreateCFProperty(svc, key, kCFAllocatorDefault, 0);
    if (!v) return NO;
    BOOL ok = NO;
    if (CFGetTypeID(v) == CFNumberGetTypeID()) {
        ok = CFNumberGetValue((CFNumberRef)v, kCFNumberSInt64Type, out) ? YES : NO;
    }
    CFRelease(v);
    return ok;
}

static BOOL regReadBool(io_service_t svc, CFStringRef key, BOOL *out) {
    CFTypeRef v = IORegistryEntryCreateCFProperty(svc, key, kCFAllocatorDefault, 0);
    if (!v) return NO;
    BOOL ok = cfReadBool(v, out);
    CFRelease(v);
    return ok;
}

static int64_t signExtend32IfNeeded(int64_t v) {
    // 32-bit OSNumber signed values may arrive zero-extended in [2^31, 2^32 - 1].
    if (v > (int64_t)INT32_MAX && v <= (int64_t)UINT32_MAX) {
        return (int64_t)(int32_t)(uint32_t)v;
    }
    return v;
}

static NSString *readMachineName(void) {
    io_registry_entry_t product = IORegistryEntryFromPath(kIOMainPortDefault, "IODeviceTree:/product");
    NSString *name = nil;
    if (product) {
        CFTypeRef v = IORegistryEntryCreateCFProperty(product, CFSTR("product-name"), kCFAllocatorDefault, 0);
        if (v && CFGetTypeID(v) == CFDataGetTypeID()) {
            NSString *s = [[NSString alloc] initWithData:(__bridge NSData *)v encoding:NSUTF8StringEncoding];
            name = [s stringByTrimmingCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@"\0"]];
        }
        if (v) CFRelease(v);
        IOObjectRelease(product);
    }
    return name.length > 0 ? name : (readSysctlString("hw.model") ?: @"Mac");
}

static NSString *readAcceleratorModel(void) {
    io_service_t accel = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOAccelerator"));
    if (!accel) return nil;
    CFTypeRef v = IORegistryEntryCreateCFProperty(accel, CFSTR("model"), kCFAllocatorDefault, 0);
    IOObjectRelease(accel);
    NSString *model = nil;
    if (v && CFGetTypeID(v) == CFStringGetTypeID()) model = [(__bridge NSString *)v copy];
    if (v) CFRelease(v);
    return model.length > 0 ? model : nil;
}

static NSString *localizedClusterName(NSString *raw) {
    return [[NSBundle mainBundle] localizedStringForKey:[@"cluster." stringByAppendingString:raw] value:raw table:nil];
}

static BOOL serviceConformsUpward(io_service_t start, const char *className) {
    io_registry_entry_t entry = start;
    IOObjectRetain(entry);
    while (entry) {
        if (IOObjectConformsTo(entry, className)) {
            IOObjectRelease(entry);
            return YES;
        }
        io_registry_entry_t parent = 0;
        kern_return_t kr = IORegistryEntryGetParentEntry(entry, kIOServicePlane, &parent);
        IOObjectRelease(entry);
        entry = kr == KERN_SUCCESS ? parent : 0;
    }
    return NO;
}

@implementation ErhaiMetricsCollector {
    ErhaiProfile *_profile;
    host_t _host;
    vm_size_t _pageSize;
    uint64_t _totalMemBytes;

    BOOL _havePrevCpu;
    uint64_t _prevUser;
    uint64_t _prevNice;
    uint64_t _prevSys;
    uint64_t _prevIdle;
    ErhaiCpuSample _lastCpuSample;

    uint8_t *_netBuf;
    size_t _netBufCap;
    BOOL _haveNetSample;
    uint64_t _prevNetNs;
    uint64_t _cumulativeRx;
    uint64_t _cumulativeTx;
    unsigned _prevIfCount;
    ErhaiIfCounter _prevIfs[kErhaiMaxTrackedIfs];
    ErhaiNetSample _lastNetSample;
    unsigned _ifKindCount;
    ErhaiIfKind _ifKinds[kErhaiMaxTrackedIfs];

    unsigned _perfLevelCount;
    unsigned _perfLevelCores[kErhaiMaxClusters];

    ErhaiSource *_clusterFreq;
    ErhaiSource *_clusterMaxFreq;
    ErhaiSource *_clusterLimitFreq;
    ErhaiSource *_cpuTemp;
    ErhaiSource *_speedLimit;
    ErhaiSource *_gpuMaxFreq;
    ErhaiSource *_gpuLimitFreq;
    ErhaiSource *_gpuIrq;
    ErhaiSource *_gpuTemp;
    ErhaiSource *_skinTemp;
    ErhaiSource *_refreshRate;
    ErhaiSource *_brightness;

    io_service_t _battery;
}

- (instancetype)initWithProfile:(ErhaiProfile *)profile {
    self = [super init];
    if (!self) return nil;
    _profile = profile;
    _host = mach_host_self();
    _pageSize = 4096;
    (void)host_page_size(_host, &_pageSize);
    (void)readSysctlU64("hw.memsize", &_totalMemBytes);

    NSMutableArray *names = [NSMutableArray array];
    int levels = 0;
    if (readSysctlInt("hw.nperflevels", &levels) && levels > 0) {
        if (levels > kErhaiMaxClusters) levels = kErhaiMaxClusters;
        for (int i = 0; i < levels; ++i) {
            char key[64];
            snprintf(key, sizeof(key), "hw.perflevel%d.physicalcpu", i);
            int cores = 0;
            if (!readSysctlInt(key, &cores) || cores <= 0) break;
            snprintf(key, sizeof(key), "hw.perflevel%d.name", i);
            NSString *name = readSysctlString(key);
            [names addObject:name ? localizedClusterName(name) : @""];
            _perfLevelCores[_perfLevelCount++] = (unsigned)cores;
        }
    }
    _clusterNames = profile.clusterNames.count > 0 ? profile.clusterNames : [names copy];
    _machineName = readMachineName();
    _gpuName = [[profile source:kErhaiSlotGpuName] string] ?: readAcceleratorModel();

    _clusterFreq = [profile source:kErhaiSlotClusterFreq];
    _clusterMaxFreq = [profile source:kErhaiSlotClusterMaxFreq];
    _clusterLimitFreq = [profile source:kErhaiSlotClusterLimitFreq];
    _cpuTemp = [profile source:kErhaiSlotCpuTemp];
    _speedLimit = [profile source:kErhaiSlotCpuSpeedLimit];
    _gpuMaxFreq = [profile source:kErhaiSlotGpuMaxFreq];
    _gpuLimitFreq = [profile source:kErhaiSlotGpuLimitFreq];
    _gpuIrq = [profile source:kErhaiSlotGpuIrq];
    _gpuTemp = [profile source:kErhaiSlotGpuTemp];
    _skinTemp = [profile source:kErhaiSlotSkinTemp];
    _refreshRate = [profile source:kErhaiSlotRefreshRate];
    _brightness = [profile source:kErhaiSlotBrightness];
    return self;
}

- (void)dealloc {
    if (_battery) IOObjectRelease(_battery);
    if (_host) mach_port_deallocate(mach_task_self(), _host);
    free(_netBuf);
}

- (BOOL)hasClusterFreq { return _clusterFreq != nil; }
- (BOOL)hasCpuTemp { return _cpuTemp != nil; }
- (BOOL)hasSpeedLimit { return _speedLimit != nil; }

// The profile's controller classes first, then the System Configuration type; an Ethernet below a USB host is USB.
- (ErhaiNetLinkKind)classifyInterface:(const char *)name {
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOBSDNameMatching(kIOMainPortDefault, 0, name));
    __block ErhaiNetLinkKind kind = ErhaiNetLinkNone;
    if (svc) {
        static NSDictionary<NSString *, NSNumber *> *kinds;
        static dispatch_once_t once;
        dispatch_once(&once, ^{
            kinds = @{ @"wifi": @(ErhaiNetLinkWiFi), @"ethernet": @(ErhaiNetLinkEthernet),
                       @"usb": @(ErhaiNetLinkUSB), @"cellular": @(ErhaiNetLinkCellular) };
        });
        [_profile.networkClasses enumerateKeysAndObjectsUsingBlock:^(NSString *cls, NSString *k, BOOL *stop) {
            if (kinds[k] && serviceConformsUpward(svc, cls.UTF8String)) {
                kind = (ErhaiNetLinkKind)kinds[k].integerValue;
                *stop = YES;
            }
        }];
    }
    if (kind == ErhaiNetLinkNone) {
        NSString *bsd = [NSString stringWithUTF8String:name];
        NSArray *all = CFBridgingRelease(SCNetworkInterfaceCopyAll());
        for (id obj in all) {
            SCNetworkInterfaceRef iface = (__bridge SCNetworkInterfaceRef)obj;
            if (![bsd isEqualToString:(__bridge NSString *)SCNetworkInterfaceGetBSDName(iface)]) continue;
            CFStringRef type = SCNetworkInterfaceGetInterfaceType(iface);
            if (CFEqual(type, kSCNetworkInterfaceTypeIEEE80211)) kind = ErhaiNetLinkWiFi;
            else if (CFEqual(type, kSCNetworkInterfaceTypeWWAN)) kind = ErhaiNetLinkCellular;
            break;
        }
    }
    if (kind == ErhaiNetLinkNone) {
        kind = svc && serviceConformsUpward(svc, "IOUSBHostDevice") ? ErhaiNetLinkUSB : ErhaiNetLinkEthernet;
    }
    if (svc) IOObjectRelease(svc);
    return kind;
}

- (ErhaiNetLinkKind)kindOfInterface:(const char *)name index:(uint16_t)index {
    for (unsigned i = 0; i < _ifKindCount; ++i) {
        if (_ifKinds[i].index == index && strcmp(_ifKinds[i].name, name) == 0) return _ifKinds[i].kind;
    }
    ErhaiNetLinkKind kind = [self classifyInterface:name];
    ErhaiIfKind *slot = &_ifKinds[_ifKindCount < kErhaiMaxTrackedIfs ? _ifKindCount++ : kErhaiMaxTrackedIfs - 1];
    slot->index = index;
    snprintf(slot->name, sizeof(slot->name), "%s", name);
    slot->kind = kind;
    return kind;
}

- (ErhaiCpuSample)sampleCpu {
    ErhaiCpuSample out = {0};
    natural_t cpuCount = 0;
    processor_info_array_t cpuInfo = NULL;
    mach_msg_type_number_t numCpuInfo = 0;
    kern_return_t kr = host_processor_info(_host, PROCESSOR_CPU_LOAD_INFO, &cpuCount, &cpuInfo, &numCpuInfo);
    if (kr != KERN_SUCCESS || !cpuInfo || cpuCount == 0) return out;

    uint64_t user = 0, nice = 0, sys = 0, idle = 0;
    for (natural_t i = 0; i < cpuCount; ++i) {
        const integer_t *ticks = &cpuInfo[(size_t)i * CPU_STATE_MAX];
        user += (uint32_t)ticks[CPU_STATE_USER];
        nice += (uint32_t)ticks[CPU_STATE_NICE];
        sys  += (uint32_t)ticks[CPU_STATE_SYSTEM];
        idle += (uint32_t)ticks[CPU_STATE_IDLE];
    }
    vm_deallocate(mach_task_self(), (vm_address_t)cpuInfo, (vm_size_t)numCpuInfo * sizeof(integer_t));

    if (_havePrevCpu) {
        uint64_t dUser = (user - _prevUser) + (nice - _prevNice);
        uint64_t dSys  = sys - _prevSys;
        uint64_t dIdle = idle - _prevIdle;
        uint64_t dTot  = dUser + dSys + dIdle;
        if (dTot == 0) {
            return _lastCpuSample;
        }
        out.userPercent   = 100.0 * (double)dUser / (double)dTot;
        out.systemPercent = 100.0 * (double)dSys / (double)dTot;
        out.totalPercent  = 100.0 * (double)(dUser + dSys) / (double)dTot;
        out.valid = YES;
        _lastCpuSample = out;
    }
    _prevUser = user;
    _prevNice = nice;
    _prevSys  = sys;
    _prevIdle = idle;
    _havePrevCpu = YES;
    return out;
}

- (ErhaiMemSample)sampleMemory {
    ErhaiMemSample out = {0};
    out.totalBytes = _totalMemBytes;
    vm_statistics64_data_t vm = {0};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    kern_return_t kr = host_statistics64(_host, HOST_VM_INFO64, (host_info64_t)&vm, &count);
    if (kr != KERN_SUCCESS) return out;

    uint64_t appPages = vm.internal_page_count > vm.purgeable_count
        ? (vm.internal_page_count - vm.purgeable_count) : 0;
    uint64_t wiredPages = vm.wire_count;
    uint64_t compPages = vm.compressor_page_count;

    out.appBytes = appPages * (uint64_t)_pageSize;
    out.wiredBytes = wiredPages * (uint64_t)_pageSize;
    out.compressedBytes = compPages * (uint64_t)_pageSize;
    out.usedBytes = (appPages + wiredPages + compPages) * (uint64_t)_pageSize;
    out.availableBytes = out.totalBytes > out.usedBytes ? (out.totalBytes - out.usedBytes) : 0;
    if (out.totalBytes > 0) {
        double pct = 100.0 * (double)out.usedBytes / (double)out.totalBytes;
        out.usedPercent = erhai_clamp_percent(pct);
    }
    out.valid = YES;
    return out;
}

- (ErhaiNetSample)sampleNetwork {
    uint64_t nowNs = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
    if (_haveNetSample && nowNs >= _prevNetNs && (nowNs - _prevNetNs) < 50000000ULL) {
        return _lastNetSample;
    }

    ErhaiNetSample out = {0};

    int mib[6] = { CTL_NET, PF_ROUTE, 0, 0, NET_RT_IFLIST2, 0 };
    size_t len = 0;
    BOOL sysctlOk = NO;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        size_t needed = 0;
        if (sysctl(mib, 6, NULL, &needed, NULL, 0) != 0 || needed == 0) {
            return _haveNetSample ? _lastNetSample : out;
        }
        size_t targetCap = needed + (needed >> 2) + 2048;
        if (attempt > 0 && _netBufCap * 2 > targetCap) {
            targetCap = _netBufCap * 2;
        }
        if (targetCap > _netBufCap) {
            uint8_t *nb = (uint8_t *)realloc(_netBuf, targetCap);
            if (!nb) return _haveNetSample ? _lastNetSample : out;
            _netBuf = nb;
            _netBufCap = targetCap;
        }
        len = _netBufCap;
        if (sysctl(mib, 6, _netBuf, &len, NULL, 0) == 0 && len > 0) {
            sysctlOk = YES;
            break;
        }
        if (errno != ENOMEM) {
            return _haveNetSample ? _lastNetSample : out;
        }
    }
    if (!sysctlOk) {
        return _haveNetSample ? _lastNetSample : out;
    }

    ErhaiIfCounter curIfs[kErhaiMaxTrackedIfs];
    unsigned curIfCount = 0;
    uint64_t tickDeltaRx = 0;
    uint64_t tickDeltaTx = 0;
    uint64_t totalRxPkts = 0;
    uint64_t totalTxPkts = 0;
    uint64_t totalErrs = 0;

    int bestRank = 0;
    uint64_t bestTraffic = 0;
    ErhaiNetLinkKind bestKind = ErhaiNetLinkNone;
    char bestName[16] = {0};

    size_t off = 0;
    const size_t minDlOffset = sizeof(struct if_msghdr2) + offsetof(struct sockaddr_dl, sdl_data);
    ErhaiRtMsgView view;
    while (erhai_rtmsg_next(_netBuf, len, &off, &view)) {
        if (view.type == RTM_IFINFO2 && view.msglen >= minDlOffset) {
            struct if_msghdr2 ifm2;
            memcpy(&ifm2, view.payload, sizeof(ifm2));
            const int reqFlags = IFF_UP | IFF_RUNNING;
            if ((ifm2.ifm_flags & reqFlags) == reqFlags && !(ifm2.ifm_flags & IFF_LOOPBACK)) {
                char ifname[16];
                if (erhai_extract_rt_ifname(view.payload, view.msglen,
                                            sizeof(struct if_msghdr2),
                                            offsetof(struct sockaddr_dl, sdl_family),
                                            offsetof(struct sockaddr_dl, sdl_nlen),
                                            offsetof(struct sockaddr_dl, sdl_data),
                                            AF_LINK, ifname, sizeof(ifname)) &&
                    erhai_is_counted_net_interface(ifname)) {
                    uint64_t ib = ifm2.ifm_data.ifi_ibytes;
                    uint64_t ob = ifm2.ifm_data.ifi_obytes;
                    totalRxPkts += ifm2.ifm_data.ifi_ipackets;
                    totalTxPkts += ifm2.ifm_data.ifi_opackets;
                    totalErrs += ifm2.ifm_data.ifi_ierrors + ifm2.ifm_data.ifi_oerrors;
                    uint64_t ifDelta = 0;

                    if (_haveNetSample) {
                        for (unsigned p = 0; p < _prevIfCount; ++p) {
                            if (_prevIfs[p].index == ifm2.ifm_index &&
                                strcmp(_prevIfs[p].name, ifname) == 0) {
                                uint64_t dRx = ib >= _prevIfs[p].ibytes ? (ib - _prevIfs[p].ibytes) : 0;
                                uint64_t dTx = ob >= _prevIfs[p].obytes ? (ob - _prevIfs[p].obytes) : 0;
                                tickDeltaRx += dRx;
                                tickDeltaTx += dTx;
                                ifDelta = dRx + dTx;
                                break;
                            }
                        }
                    }

                    if (curIfCount < kErhaiMaxTrackedIfs) {
                        ErhaiIfCounter *slot = &curIfs[curIfCount++];
                        slot->index = ifm2.ifm_index;
                        memcpy(slot->name, ifname, sizeof(slot->name));
                        slot->ibytes = ib;
                        slot->obytes = ob;
                    }

                    ErhaiNetLinkKind kind = [self kindOfInterface:ifname index:ifm2.ifm_index];
                    // Prefer an interface carrying live packets or real received frames over an empty stub en0.
                    int rank = (ifDelta > 0) ? 4 : ((ib > 0) ? (kind == ErhaiNetLinkWiFi ? 3 : 2) : 1);
                    if (rank > bestRank || (rank == bestRank && ifDelta > bestTraffic)) {
                        bestRank = rank;
                        bestTraffic = ifDelta;
                        bestKind = kind;
                        memcpy(bestName, ifname, sizeof(bestName));
                    }
                }
            }
        }
    }

    uint64_t prevCumRx = _cumulativeRx;
    uint64_t prevCumTx = _cumulativeTx;
    _cumulativeRx += tickDeltaRx;
    _cumulativeTx += tickDeltaTx;

    double dtSec = (_haveNetSample && nowNs > _prevNetNs) ? (double)(nowNs - _prevNetNs) / 1e9 : 0.0;
    out.valid = YES;
    out.activeLink = curIfCount > 0;
    out.primaryKind = out.activeLink ? bestKind : ErhaiNetLinkNone;
    memcpy(out.primaryInterface, bestName, sizeof(out.primaryInterface));
    if (_haveNetSample && dtSec <= 15.0) {
        out.rxBytesPerSec = erhai_compute_net_rate(prevCumRx, _cumulativeRx, dtSec);
        out.txBytesPerSec = erhai_compute_net_rate(prevCumTx, _cumulativeTx, dtSec);
    } else {
        out.rxBytesPerSec = 0;
        out.txBytesPerSec = 0;
    }
    out.sessionRxBytes = _cumulativeRx;
    out.sessionTxBytes = _cumulativeTx;
    out.totalRxPackets = totalRxPkts;
    out.totalTxPackets = totalTxPkts;
    out.totalErrors = totalErrs;

    _prevIfCount = curIfCount;
    if (curIfCount > 0) {
        memcpy(_prevIfs, curIfs, (size_t)curIfCount * sizeof(ErhaiIfCounter));
    }
    _prevNetNs = nowNs;
    _haveNetSample = YES;
    _lastNetSample = out;
    return out;
}

- (void)sampleIPv4AddressesInto:(ErhaiMenuDetails *)out primaryInterface:(const char *)primaryIf {
    struct ifaddrs *ifap = NULL;
    if (getifaddrs(&ifap) != 0 || !ifap) return;

    size_t listUsed = 0;
    BOOL primaryRoutable = NO;
    for (struct ifaddrs *ifa = ifap; ifa != NULL; ifa = ifa->ifa_next) {
        if (!ifa->ifa_name || !ifa->ifa_addr) continue;
        if (ifa->ifa_addr->sa_family != AF_INET) continue;
        if ((ifa->ifa_flags & (IFF_UP | IFF_RUNNING)) != (IFF_UP | IFF_RUNNING)) continue;
        if (ifa->ifa_flags & IFF_LOOPBACK) continue;
        if (!erhai_is_counted_net_interface(ifa->ifa_name)) continue;

        char ipBuf[INET_ADDRSTRLEN] = {0};
        const struct sockaddr_in *sin = (const struct sockaddr_in *)ifa->ifa_addr;
        if (!inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf))) continue;
        BOOL routable = (strncmp(ipBuf, "169.254.", 8) != 0);

        BOOL isPrimaryIf = (primaryIf && primaryIf[0] != '\0' && strcmp(ifa->ifa_name, primaryIf) == 0);
        if (isPrimaryIf) {
            if (out->primaryIpv4[0] == '\0' || (!primaryRoutable && routable)) {
                snprintf(out->primaryIpv4, sizeof(out->primaryIpv4), "%s", ipBuf);
                primaryRoutable = routable;
            }
        }

        if (listUsed < sizeof(out->activeIfList) - 4) {
            int wrote = snprintf(out->activeIfList + listUsed,
                                 sizeof(out->activeIfList) - listUsed,
                                 "%s%s:%s", listUsed ? " · " : "", ifa->ifa_name, ipBuf);
            if (wrote > 0) {
                size_t adv = (size_t)wrote;
                listUsed += (adv < sizeof(out->activeIfList) - listUsed) ? adv : (sizeof(out->activeIfList) - 1 - listUsed);
            }
        }
    }
    freeifaddrs(ifap);
}

- (void)sampleClustersInto:(ErhaiMenuDetails *)out {
    if (!(out->available & ErhaiAvailableClusterFreq)) {
        out->clusterCount = _perfLevelCount;
        for (unsigned i = 0; i < _perfLevelCount; ++i) {
            out->clusters[i].cores = _perfLevelCores[i];
            out->clusters[i].nameIndex = i;
        }
        return;
    }
    NSUInteger n = MIN([_clusterFreq count], (NSUInteger)kErhaiMaxClusters);
    double order[kErhaiMaxClusters];
    for (NSUInteger d = 0; d < n; ++d) {
        ErhaiClusterInfo *c = &out->clusters[d];
        double max = 0;
        c->freqValid = [_clusterFreq read:&c->mhz at:d];
        BOOL hasMax = [_clusterMaxFreq read:&max at:d];
        if (![_clusterLimitFreq read:&c->limitMhz at:d]) c->limitMhz = max;
        order[d] = hasMax ? max : c->mhz;
    }
    // Fastest first, the order of hw.perflevelN and of the profile's names.
    for (NSUInteger i = 0; i < n; ++i) {
        for (NSUInteger j = i + 1; j < n; ++j) {
            if (order[j] > order[i]) {
                double o = order[i]; order[i] = order[j]; order[j] = o;
                ErhaiClusterInfo t = out->clusters[i]; out->clusters[i] = out->clusters[j]; out->clusters[j] = t;
            }
        }
    }
    out->clusterCount = (unsigned)n;
    for (unsigned i = 0; i < n; ++i) {
        out->clusters[i].nameIndex = i;
        out->clusters[i].cores = _perfLevelCount == n ? _perfLevelCores[i] : 0;
    }
}

- (ErhaiMenuDetails)sampleDetails:(ErhaiDetail)what primaryInterface:(const char *)primaryIf {
    ErhaiMenuDetails out = {0};
    if ([_clusterFreq count]) out.available |= ErhaiAvailableClusterFreq;
    if ([_cpuTemp count]) out.available |= ErhaiAvailableCpuTemp;
    if ([_speedLimit count]) out.available |= ErhaiAvailableSpeedLimit;
    if ([_gpuMaxFreq count]) out.available |= ErhaiAvailableGpuFreq;
    if ([_brightness count]) out.available |= ErhaiAvailableBrightness;

    if (what & ErhaiDetailClusters) [self sampleClustersInto:&out];
    if (what & ErhaiDetailCpuTemp) out.cpuTempValid = [_cpuTemp read:&out.cpuTempC];
    if (what & ErhaiDetailSpeedLimit) out.speedLimitValid = [_speedLimit read:&out.speedLimitPct];

    if (what & ErhaiDetailLoad) {
        out.loadValid = getloadavg(out.load, 3) >= 3;
    }

    if (what & ErhaiDetailMemory) {
        struct xsw_usage xsw = {0};
        size_t xswSize = sizeof(xsw);
        if (sysctlbyname("vm.swapusage", &xsw, &xswSize, NULL, 0) == 0 && xswSize >= sizeof(xsw)) {
            out.swapValid = YES;
            out.swapUsedBytes = xsw.xsu_used;
        }
        int pressure = 0;
        if (readSysctlInt("kern.memorystatus_vm_pressure_level", &pressure)) {
            out.pressureValid = YES;
            out.pressureLevel = pressure;
        }
    }

    if (what & ErhaiDetailAddresses) [self sampleIPv4AddressesInto:&out primaryInterface:primaryIf];

    if (what & ErhaiDetailHardware) {
        if ([_gpuMaxFreq read:&out.gpuMaxMhz]) {
            out.gpuFreqValid = YES;
            if (![_gpuLimitFreq read:&out.gpuLimitMhz]) out.gpuLimitMhz = out.gpuMaxMhz;
        }
        double irq = 0;
        out.gpuIrqActive = [_gpuIrq read:&irq] && irq != 0;
        out.gpuTempValid = [_gpuTemp read:&out.gpuTempC];
        out.skinTempValid = [_skinTemp read:&out.skinTempC];

        CGDisplayModeRef dmode = CGDisplayCopyDisplayMode(CGMainDisplayID());
        if (dmode) {
            size_t pw = CGDisplayModeGetPixelWidth(dmode);
            size_t ph = CGDisplayModeGetPixelHeight(dmode);
            if (pw > 0 && ph > 0) {
                out.displayValid = YES;
                out.displayWidthPx = (uint32_t)pw;
                out.displayHeightPx = (uint32_t)ph;
                out.displayRefreshHz = CGDisplayModeGetRefreshRate(dmode);
            }
            CGDisplayModeRelease(dmode);
        }
        double hz = 0;
        if ([_refreshRate read:&hz] && hz > 0) out.displayRefreshHz = hz;
        out.brightnessValid = [_brightness read:&out.brightnessPct];

        struct statfs fs;
        if (statfs("/System/Volumes/Data", &fs) == 0 || statfs("/", &fs) == 0) {
            uint64_t bsize = (uint64_t)fs.f_bsize;
            uint64_t total = (uint64_t)fs.f_blocks * bsize;
            uint64_t avail = (uint64_t)fs.f_bavail * bsize;
            if (total > 0) {
                out.storageValid = YES;
                out.storageTotalBytes = total;
                out.storageUsedBytes = total > avail ? (total - avail) : 0;
            }
        }

        struct timeval bt = {0};
        size_t btSize = sizeof(bt);
        if (sysctlbyname("kern.boottime", &bt, &btSize, NULL, 0) == 0 && bt.tv_sec > 0) {
            time_t nowSec = time(NULL);
            if (nowSec > bt.tv_sec) {
                out.uptimeValid = YES;
                out.uptimeSeconds = (uint64_t)(nowSec - bt.tv_sec);
            }
        }
        size_t relSize = sizeof(out.kernelRelease) - 1;
        (void)sysctlbyname("kern.osrelease", out.kernelRelease, &relSize, NULL, 0);
    }
    return out;
}

- (ErhaiPowerSample)readPowerFull:(BOOL)full {
    ErhaiPowerSample out = {0};
    out.timeToFullMin = 65535;
    out.timeToEmptyMin = 65535;

    if (!_battery) {
        _battery = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSmartBattery"));
    }
    io_service_t batt = _battery;
    if (!batt) return out;

    BOOL rawExt = NO, ext = NO;
    BOOL hasRawExt = regReadBool(batt, CFSTR("AppleRawExternalConnected"), &rawExt);
    BOOL hasExt = regReadBool(batt, CFSTR(kIOPMPSExternalConnectedKey), &ext);
    out.online = hasRawExt ? rawExt : ext;
    (void)regReadBool(batt, CFSTR(kIOPMPSIsChargingKey), &out.charging);
    (void)regReadBool(batt, CFSTR("FullyCharged"), &out.fullyCharged);

    CFTypeRef telRef = IORegistryEntryCreateCFProperty(batt, CFSTR("PowerTelemetryData"), kCFAllocatorDefault, 0);
    if (telRef && CFGetTypeID(telRef) == CFDictionaryGetTypeID()) {
        CFDictionaryRef tel = (CFDictionaryRef)telRef;
        int64_t vin = 0, iin = 0, pin = 0, pbatt = 0, load = 0;
        BOOL hasPin = cfReadInt64(tel, CFSTR("SystemPowerIn"), &pin);
        BOOL hasBatt = cfReadInt64(tel, CFSTR("BatteryPower"), &pbatt);
        BOOL hasLoad = cfReadInt64(tel, CFSTR("SystemLoad"), &load);
        if (cfReadInt64(tel, CFSTR("SystemVoltageIn"), &vin) && vin > 0) out.systemVoltageInMv = (uint32_t)vin;
        if (cfReadInt64(tel, CFSTR("SystemCurrentIn"), &iin) && iin > 0) out.systemCurrentInMa = (uint32_t)iin;
        if (hasPin && pin > 0) out.systemPowerInMw = (uint64_t)pin;
        if (hasBatt) out.batteryPowerMw = pbatt;
        if (hasLoad && load > 0) out.systemLoadMw = (uint64_t)load;
        out.telemetryValid = hasPin || hasBatt || hasLoad;
    }
    if (telRef) CFRelease(telRef);

    BOOL installed = YES;
    out.batteryInstalled = regReadBool(batt, CFSTR(kIOPMPSBatteryInstalledKey), &installed) ? installed : YES;
    out.valid = hasRawExt || hasExt || out.telemetryValid;

    if (full) {
        int64_t curCap = 0, maxCap = 100, volt = 0, amp = 0, temp = 0, ttf = 65535, tte = 65535;
        if (out.batteryInstalled && regReadInt64(batt, CFSTR(kIOPMPSCurrentCapacityKey), &curCap)) {
            if (regReadInt64(batt, CFSTR(kIOPMPSMaxCapacityKey), &maxCap) && maxCap > 0 && maxCap != 100) {
                out.percent = (int)((curCap * 100 + maxCap / 2) / maxCap);
            } else {
                out.percent = (int)curCap;
            }
            if (out.percent < 0) out.percent = 0;
            if (out.percent > 100) out.percent = 100;
            out.valid = YES;
        }
        if (regReadInt64(batt, CFSTR(kIOPMPSVoltageKey), &volt) && volt > 0) {
            out.voltageMv = (int)volt;
        }
        if (regReadInt64(batt, CFSTR("InstantAmperage"), &amp) ||
            regReadInt64(batt, CFSTR(kIOPMPSAmperageKey), &amp)) {
            out.amperageMa = (int)signExtend32IfNeeded(amp);
        }
        if (regReadInt64(batt, CFSTR("Temperature"), &temp)) {
            out.temperatureC = (double)signExtend32IfNeeded(temp) / 100.0;
            if (out.temperatureC > -40.0 && out.temperatureC < 120.0) {
                out.temperatureValid = YES;
            }
        }
        if (regReadInt64(batt, CFSTR("AvgTimeToFull"), &ttf) && ttf > 0 && ttf < 65535) {
            out.timeToFullMin = (unsigned)ttf;
        }
        if (regReadInt64(batt, CFSTR("AvgTimeToEmpty"), &tte) && tte > 0 && tte < 65535) {
            out.timeToEmptyMin = (unsigned)tte;
        }
        // Health: the full charge capacity over the design capacity, in mAh. Apple silicon publishes MaxCapacity as
        // a percentage, so the mAh is NominalChargeCapacity or AppleRawMaxCapacity there.
        int64_t design = 0, full = 0, cycles = 0;
        if (out.batteryInstalled && regReadInt64(batt, CFSTR(kIOPMPSDesignCapacityKey), &design) && design > 0 &&
            (regReadInt64(batt, CFSTR("NominalChargeCapacity"), &full) ||
             regReadInt64(batt, CFSTR("AppleRawMaxCapacity"), &full) ||
             (regReadInt64(batt, CFSTR(kIOPMPSMaxCapacityKey), &full) && full > 100)) && full > 0) {
            out.healthValid = YES;
            out.healthPct = MIN(100.0, 100.0 * (double)full / (double)design);
        }
        if (out.batteryInstalled && regReadInt64(batt, CFSTR(kIOPMPSCycleCountKey), &cycles) && cycles >= 0) {
            out.cyclesValid = YES;
            out.cycleCount = (unsigned)cycles;
        }
        CFTypeRef adRef = IORegistryEntryCreateCFProperty(batt, CFSTR(kIOPMPSAdapterDetailsKey), kCFAllocatorDefault, 0);
        if (adRef && CFGetTypeID(adRef) == CFDictionaryGetTypeID()) {
            CFDictionaryRef ad = (CFDictionaryRef)adRef;
            int64_t watts = 0;
            if (cfReadInt64(ad, CFSTR(kIOPMPSAdapterDetailsWattsKey), &watts) && watts > 0) {
                out.adapterWatts = (uint32_t)watts;
            }
            CFTypeRef descRef = CFDictionaryGetValue(ad, CFSTR(kIOPMPSAdapterDetailsDescriptionKey));
            if (descRef && CFGetTypeID(descRef) == CFStringGetTypeID()) {
                CFStringGetCString((CFStringRef)descRef, out.adapterDescription,
                                   sizeof(out.adapterDescription), kCFStringEncodingUTF8);
            }
        }
        if (adRef) CFRelease(adRef);
    }

    return out;
}

@end
