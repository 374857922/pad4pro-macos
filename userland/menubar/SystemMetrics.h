// SPDX-License-Identifier: BSD-2-Clause-Patent
// System metrics for ErhaiStatus: Mach CPU and VM counters, NET_RT_IFLIST2 throughput, AppleSmartBattery power, and
// the details the panel shows, from the system or from the device profile's sources.
#import <Foundation/Foundation.h>
#import "Profile.h"

typedef struct {
    BOOL valid;
    double totalPercent;
    double userPercent;
    double systemPercent;
} ErhaiCpuSample;

typedef struct {
    BOOL valid;
    uint64_t totalBytes;
    uint64_t usedBytes;
    uint64_t appBytes;
    uint64_t wiredBytes;
    uint64_t compressedBytes;
    uint64_t availableBytes;
    double usedPercent;
} ErhaiMemSample;

typedef NS_ENUM(NSInteger, ErhaiNetLinkKind) {
    ErhaiNetLinkNone = 0,
    ErhaiNetLinkWiFi,
    ErhaiNetLinkEthernet,
    ErhaiNetLinkUSB,
    ErhaiNetLinkCellular,
};

typedef struct {
    BOOL valid;
    BOOL activeLink;
    ErhaiNetLinkKind primaryKind;
    char primaryInterface[16];
    uint64_t rxBytesPerSec;
    uint64_t txBytesPerSec;
    uint64_t sessionRxBytes;
    uint64_t sessionTxBytes;
    uint64_t totalRxPackets;
    uint64_t totalTxPackets;
    uint64_t totalErrors;
} ErhaiNetSample;

enum { kErhaiMaxClusters = 4 };

typedef struct {
    unsigned cores;
    unsigned nameIndex;
    BOOL freqValid;
    double mhz;
    double limitMhz;
} ErhaiClusterInfo;

// What a details sample reads; the panel asks only for what it shows.
typedef NS_OPTIONS(uint32_t, ErhaiDetail) {
    ErhaiDetailClusters = 1u << 0,
    ErhaiDetailCpuTemp = 1u << 1,
    ErhaiDetailMemory = 1u << 2,
    ErhaiDetailLoad = 1u << 3,
    ErhaiDetailAddresses = 1u << 4,
    ErhaiDetailSpeedLimit = 1u << 5,
    ErhaiDetailHardware = 1u << 6,
};

// Profile sources found on this machine; a configured source that is not found hides its row.
typedef NS_OPTIONS(uint32_t, ErhaiAvailable) {
    ErhaiAvailableClusterFreq = 1u << 0,
    ErhaiAvailableCpuTemp = 1u << 1,
    ErhaiAvailableSpeedLimit = 1u << 2,
    ErhaiAvailableGpuFreq = 1u << 3,
    ErhaiAvailableBrightness = 1u << 4,
};

typedef struct {
    ErhaiAvailable available;
    unsigned clusterCount;
    ErhaiClusterInfo clusters[kErhaiMaxClusters];
    BOOL cpuTempValid;
    double cpuTempC;
    BOOL speedLimitValid;
    double speedLimitPct;
    BOOL loadValid;
    double load[3];
    BOOL swapValid;
    uint64_t swapUsedBytes;
    BOOL pressureValid;
    int pressureLevel;    // kern.memorystatus_vm_pressure_level: 1 normal, 2 warn, 4 critical

    char primaryIpv4[24];
    char activeIfList[64];

    BOOL gpuIrqActive;
    BOOL gpuTempValid;
    double gpuTempC;
    BOOL skinTempValid;
    double skinTempC;
    BOOL gpuFreqValid;
    double gpuMaxMhz;
    double gpuLimitMhz;

    BOOL displayValid;
    uint32_t displayWidthPx;
    uint32_t displayHeightPx;
    double displayRefreshHz;
    BOOL brightnessValid;
    double brightnessPct;

    BOOL storageValid;
    uint64_t storageTotalBytes;
    uint64_t storageUsedBytes;

    BOOL uptimeValid;
    uint64_t uptimeSeconds;
    char kernelRelease[32];
} ErhaiMenuDetails;

typedef struct {
    BOOL valid;
    BOOL batteryInstalled;
    BOOL online;          // AppleRawExternalConnected (fallback: ExternalConnected)
    BOOL charging;
    BOOL fullyCharged;
    int percent;
    int voltageMv;
    int amperageMa;
    double temperatureC;
    BOOL temperatureValid;
    unsigned timeToFullMin;
    unsigned timeToEmptyMin;
    uint32_t adapterWatts;
    char adapterDescription[64];
    BOOL healthValid;
    double healthPct;     // full charge capacity over design capacity
    BOOL cyclesValid;
    unsigned cycleCount;
    BOOL telemetryValid;
    uint32_t systemVoltageInMv;
    uint32_t systemCurrentInMa;
    uint64_t systemPowerInMw;
    int64_t batteryPowerMw;
    uint64_t systemLoadMw;
} ErhaiPowerSample;

NS_ASSUME_NONNULL_BEGIN

@interface ErhaiMetricsCollector : NSObject

- (instancetype)initWithProfile:(ErhaiProfile *)profile;

@property (nonatomic, readonly, copy) NSString *machineName;
// Names of the CPU clusters, fastest first; ErhaiClusterInfo.nameIndex indexes this list.
@property (nonatomic, readonly, copy) NSArray<NSString *> *clusterNames;
@property (nonatomic, readonly, copy, nullable) NSString *gpuName;
@property (nonatomic, readonly) BOOL hasClusterFreq;
@property (nonatomic, readonly) BOOL hasCpuTemp;
@property (nonatomic, readonly) BOOL hasSpeedLimit;

- (ErhaiCpuSample)sampleCpu;
- (ErhaiMemSample)sampleMemory;
- (ErhaiNetSample)sampleNetwork;
- (ErhaiMenuDetails)sampleDetails:(ErhaiDetail)what primaryInterface:(nullable const char *)primaryIf;
- (ErhaiPowerSample)readPowerFull:(BOOL)full;

@end

NS_ASSUME_NONNULL_END
