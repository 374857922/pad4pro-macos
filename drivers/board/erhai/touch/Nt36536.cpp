// SPDX-License-Identifier: BSD-2-Clause-Patent
// HID integration derived from ErhaiTouch, copyright 2026 Leo Zhang and macOS-DroidVM contributors.
// Origin: lenzhang/UniXNU-xiaomipad8pro@ba3f4c833e93e47a319d8a6668f6b2baf06d4311 (native touch screen and injection).
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMessage.h>
#include <IOKit/IONotifier.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
// Shared IRQ dispatcher: lenzhang/UniXNU-xiaomipad8pro@3365412ecd7bfe63fd7a7c83e309a25c8bec6119.
// IRQ and recovery facts: linux-sm8750@91cf63eb6f80c6dec942f7bdc95cb6b031677387,
// arch/arm64/boot/dts/qcom/sm8750-erhai.dts and drivers/input/touchscreen/nt36536.
#include "BootArg.h"
#include "../../../common/tlmm/Sm8750TlmmIrq.h"
#include "../../../common/privilege/CallerPrivilege.h"
#include <Sm8750BoardServices.h>
#include <Sm8750DisplayFollow.h>
#include <Sm8750DpuSteady.h>
#include <Sm8750PowerContract.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hidevent/IOHIDEventService.h>
#include <IOKit/hidsystem/IOHIDParameter.h>
#include <IOKit/hidsystem/IOLLEvent.h>
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include <sys/vnode.h>
#include <sys/proc.h>
#include <libkern/crypto/sha2.h>
#include "ErhaiBoard.h"
#include "TouchFirmware.h"
#include "TouchWake.h"
#include "TouchSleepTrace.h"
#include "TouchDoubleTap.h"
#include "TouchRotation.h"
#include "TouchScreen.h"
#include "TouchInject.h"
#include "SpiEngine.h"
static inline void touch_sleep_ms(unsigned ms) { IOSleep(ms); }
#include "Nt36536Protocol.h"
#include "PenEvents.h"

using namespace erhai;
using namespace erhaitouch;
using namespace sm8750touch;

#define PEN_IN_USE "ErhaiPenInUse"
extern "C" void sm8750_cpu_input_boost(void);
extern "C" void sm8750_gpu_input_boost(void);
extern "C" void sm8750_display_input(void);   // the panel leaves the 30 Hz of a still picture (Sm8750Dpu)
extern "C" void sm8750_display_pen(bool touches);   // no pointer under the tip (NativeGopDisplay)

static_assert(erhai::height == sm8750touchboard::panel_width && erhai::width == sm8750touchboard::panel_height,
              "NT36536 sensor axes must match board.toml panel active size");

namespace {
bool hasDirection(const Pin &pin, bool out) {
    const uint32_t ctl = pin.regs[0];
    return !(ctl & (0xfu << 2)) && bool(ctl & (1u << 9)) == out &&
           (!(ctl & (1u << 11)) || (ctl & (1u << 12)));
}

void logPin(const Pin &pin, unsigned n, const char *name) {
    if (!pin.map) {
        IOLog("ErhaiTouch: %s GPIO%u unmapped\n", name, n);
        return;
    }
    const uint32_t ctl = pin.regs[0], io = pin.regs[1];
    IOLog("ErhaiTouch: %s GPIO%u ctl=%08x (was %08x) mux=%u oe=%u io=%08x in=%u out=%u\n",
          name, n, ctl, pin.control, (ctl >> 2) & 0xf, (ctl >> 9) & 1, io, io & 1, (io >> 1) & 1);
}

uint64_t nowMs() {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000;
}

// mach_absolute_time excludes system sleep. Keep all trace timestamps on the continuous clock.
uint64_t traceMs() {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_continuous_time(), &ns);
    return ns / 1000000;
}

IOBufferMemoryDescriptor *loadImage() {
    auto ctx = vfs_context_kernel();
    vnode_t file = nullptr;
    if (vnode_lookup(firmwarePath, 0, &file, ctx)) return nullptr;
    auto *buf = IOBufferMemoryDescriptor::withCapacity(imageSize, kIODirectionNone);
    bool ok = false;
    if (buf && vnode_isreg(file)) {
        int residual = imageSize;
        auto *data = static_cast<char *>(buf->getBytesNoCopy());
        int err = vn_rdwr(UIO_READ, file, data, imageSize, 0, UIO_SYSSPACE, 0,
                          vfs_context_ucred(ctx), &residual, kernproc);
        if (!err && !residual) {
            SHA256_CTX sha;
            uint8_t hash[32];
            SHA256_Init(&sha);
            SHA256_Update(&sha, data, imageSize);
            SHA256_Final(hash, &sha);
            ok = memcmp(hash, digest, sizeof(hash)) == 0;
        }
    }
    vnode_put(file);
    if (!ok) OSSafeReleaseNULL(buf);
    return buf;
}
}

// The pen as the driver of a graphics tablet presents one. IOHIDEventDriver's digitizer events lose the pressure and the tilt in
// WindowServer (SkyLight, EventTranslator::hidevent_to_nxevent_translation reads the pressure as an integer of 0 or 1), but an
// NXEventExt inside a vendor event of this usage, IOHIDSystem::postEvent's form, is taken as the event itself.
class ErhaiPenService : public IOHIDEventService {
    OSDeclareDefaultStructors(ErhaiPenService)
    static constexpr uint32_t kPageAppleVendor = 0xff00, kUsageNXEvent = 0x17;   // AppleHIDUsageTables.h
    static constexpr uint16_t kVendorId = 0x1af4, kTabletId = 0x5055;
    static constexpr uint16_t kGeneralStylus = 0x0802;   // Wacom's transducer code, by which Qt knows a stylus (qnsview_tablet.mm)
    uint32_t modifiers = 0;
    uint32_t clickMs = 500;   // EV_DCLICKTIME, until the double-click speed of System Settings arrives

protected:
    bool handleStart(IOService *provider) override;
    OSString *getTransport() override { return OSDynamicCast(OSString, getProperty(kIOHIDTransportKey)); }
    OSString *getProduct() override { return OSDynamicCast(OSString, getProperty(kIOHIDProductKey)); }
    OSArray *getDeviceUsagePairs() override { return OSDynamicCast(OSArray, getProperty(kIOHIDDeviceUsagePairsKey)); }

public:
    IOReturn setSystemProperties(OSDictionary *properties) override;
    uint32_t doubleClickMs() const { return __atomic_load_n(&clickMs, __ATOMIC_RELAXED); }
    void post(const erhaitouch::stylus::PenEvent &pen);
};
OSDefineMetaClassAndStructors(ErhaiPenService, IOHIDEventService)

bool ErhaiPenService::handleStart(IOService *provider) {
    if (!IOHIDEventService::handleStart(provider)) return false;
    OSDictionary *pair = OSDictionary::withCapacity(2);
    OSNumber *page = OSNumber::withNumber(kPageAppleVendor, 32), *usage = OSNumber::withNumber(kUsageNXEvent, 32);
    const OSObject *first = pair;
    OSArray *pairs = nullptr;
    if (pair && page && usage && pair->setObject(kIOHIDDeviceUsagePageKey, page) && pair->setObject(kIOHIDDeviceUsageKey, usage))
        pairs = OSArray::withObjects(&first, 1);
    // The event system sends the modifier keys to a service that asks for them, as IOHIDSystem does: an NXEventExt carries its own.
    const bool ok = pairs && setProperty(kIOHIDDeviceUsagePairsKey, pairs) && setProperty(kIOHIDServiceGlobalModifiersUsageKey, 1, 32) &&
                    setProperty(kIOHIDTransportKey, "SPI") && setProperty(kIOHIDProductKey, "NT36536 Active Pen") &&
                    setProperty(kIOHIDBuiltInKey, true);
    OSSafeReleaseNULL(pairs);
    OSSafeReleaseNULL(usage);
    OSSafeReleaseNULL(page);
    OSSafeReleaseNULL(pair);
    return ok;
}

IOReturn ErhaiPenService::setSystemProperties(OSDictionary *properties) {
    if (properties) {
        if (auto *flags = OSDynamicCast(OSNumber, properties->getObject(kIOHIDKeyboardGlobalModifiersKey)))
            __atomic_store_n(&modifiers, flags->unsigned32BitValue(), __ATOMIC_RELAXED);
        if (auto *ns = OSDynamicCast(OSNumber, properties->getObject(kIOHIDClickTimeKey)))
            __atomic_store_n(&clickMs, uint32_t(ns->unsigned64BitValue() / 1000000), __ATOMIC_RELAXED);
    }
    return IOHIDEventService::setSystemProperties(properties);
}

void ErhaiPenService::post(const erhaitouch::stylus::PenEvent &pen) {
    using namespace erhaitouch::stylus;
    const PenAxes &axes = pen.sample.axes;
    const uint16_t device = pen.eraser ? 2 : 1;
    const uint64_t now = mach_absolute_time();
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(now, &ns);

    NXEventExt out{};
    NXEventData &data = out.payload.data;
    out.payload.time = ns;
    out.payload.flags = SInt32(__atomic_load_n(&modifiers, __ATOMIC_RELAXED));
    out.payload.service_id = getRegistryEntryID();
    if (pen.kind == PenEvent::Enter || pen.kind == PenEvent::Leave) {
        out.payload.type = NX_TABLETPROXIMITY;
        out.extension.flags = NX_EVENT_EXTENSION_LOCATION_INVALID;
        data.proximity.vendorID = kVendorId;
        data.proximity.tabletID = kTabletId;
        data.proximity.pointerID = data.proximity.deviceID = device;
        data.proximity.vendorPointerType = kGeneralStylus;
        data.proximity.uniqueID = data.proximity.pointerSerialNumber = 1;
        data.proximity.capabilityMask = NX_TABLET_CAPABILITY_DEVICEIDMASK | NX_TABLET_CAPABILITY_ABSXMASK |
            NX_TABLET_CAPABILITY_ABSYMASK | NX_TABLET_CAPABILITY_BUTTONSMASK | NX_TABLET_CAPABILITY_TILTXMASK |
            NX_TABLET_CAPABILITY_TILTYMASK | NX_TABLET_CAPABILITY_PRESSUREMASK;
        data.proximity.pointerType = pen.eraser ? NX_TABLET_POINTER_ERASER : NX_TABLET_POINTER_PEN;
        data.proximity.enterProximity = pen.kind == PenEvent::Enter;
    } else {
        NXTabletPointData point{};
        point.x = pen.sample.point.x;
        point.y = pen.sample.point.y;
        point.buttons = (axes.flags & kTip ? NX_TABLET_BUTTON_PENTIPMASK : 0) |
                        (axes.flags & kBarrel ? NX_TABLET_BUTTON_PENLOWERSIDEMASK : 0);
        point.pressure = UInt16(axes.pressure * 65535 / kPressureMax);
        point.tilt.x = tabletTilt(axes.tiltX);
        point.tilt.y = tabletTilt(-axes.tiltY);
        point.deviceID = device;
        out.payload.location.x = SInt32(unitFloat(uint32_t(pen.sample.point.x), kXMax));
        out.payload.location.y = SInt32(unitFloat(uint32_t(pen.sample.point.y), kYMax));
        out.extension.flags = NX_EVENT_EXTENSION_LOCATION_TYPE_FLOAT | NX_EVENT_EXTENSION_LOCATION_DEVICE_SCALED;
        if (pen.kind == PenEvent::Down || pen.kind == PenEvent::Up) {
            const bool press = pen.kind == PenEvent::Down;
            out.payload.type = pen.right ? (press ? NX_RMOUSEDOWN : NX_RMOUSEUP) : (press ? NX_LMOUSEDOWN : NX_LMOUSEUP);
            data.mouse.eventNum = SInt16(pen.press);
            data.mouse.click = pen.clicks;
            data.mouse.pressure = UInt8(point.pressure ? max(point.pressure >> 8, 1) : 0);
            data.mouse.buttonNumber = pen.right;
            data.mouse.subType = NX_SUBTYPE_TABLET_POINT;
            data.mouse.tablet.point = point;
        } else {
            out.payload.type = pen.kind == PenEvent::Move ? NX_MOUSEMOVED : pen.right ? NX_RMOUSEDRAGGED : NX_LMOUSEDRAGGED;
            data.mouseMove.subType = NX_SUBTYPE_TABLET_POINT;
            data.mouseMove.tablet.point = point;
        }
    }
    IOHIDEvent *event = IOHIDEvent::vendorDefinedEvent(now, kPageAppleVendor, kUsageNXEvent, 0,
                                                       reinterpret_cast<UInt8 *>(&out), sizeof(out));
    if (!event) return;
    sm8750_display_pen(axes.flags & kTip);
    dispatchEvent(event);
    event->release();
}

class ErhaiTouchHID : public IOService {
    OSDeclareDefaultStructors(ErhaiTouchHID)
    erhaitouch::EngineBus spi{};
    Pin interrupt{};
    sm8750tlmm::Pin irqPin{};
    IOBufferMemoryDescriptor *firmware = nullptr;
    IONotifier *sleepNotifier = nullptr;
    IONotifier *keyboardPublishNotifier = nullptr;
    IONotifier *keyboardInterestNotifier = nullptr;
    IOService *keyboardService = nullptr;
    IOLock *lidLock = nullptr;
    void *pendingSleepRef = nullptr;
    volatile uint32_t stopping = 0, running = 0;
    volatile uint32_t displayDark = 0, systemAsleep = 0;
    volatile uint32_t doubleTapEnabled = 0, lidOpen = 0;
    volatile uint32_t inPlatformSleep = 0, workerBusy = 0;
    bool configured = false, wide = false, recoveryPending = false;
    bool s2idleTouchArmed = false, s2idleTouchWakeConfirmed = false;
    uint32_t s2idleArmOk = 0, s2idleArmFail = 0, s2idleTouchWakes = 0, s2idleTouchConfirmed = 0, s2idleTouchRejected = 0;
    uint32_t s2idleLastGestureStatus = 0, s2idleLastGestureId = 0, s2idleLastGestureCode = 0;
    volatile uint32_t s2idleDiagDirty = 0;
    uint8_t bootFwVer = 0;
    TouchWakeMachine wakeState{};
    TouchSleepTrace sleepTrace{};
    volatile uint32_t sleepTracePending = 0;
    DisplayDoubleTap tap{};
    bool softwareArmed = false, hwGestureArmed = false, armSampledThisDark = false;
    uint32_t softFrames = 0, softContacts = 0, armConfig = 0, armLevel = 0, armPending = 0;
    uint32_t armReset = 0, armMs = 0, armFirmware = 0;
    uint32_t requestedMode() const { return __atomic_load_n(&doubleTapEnabled, __ATOMIC_ACQUIRE); }
    uint32_t publishedWakes = ~0u, publishedReloads = ~0u, publishedSkips = ~0u;
    bool publishedAsleep = false, publishedGestureArmed = false;
    uint32_t publishedDtwArmOk = ~0u, publishedDtwArmFail = ~0u, publishedDtwIrq = ~0u, publishedDtwWakeReq = ~0u;
    sm8750display::Follow displayFollow{}, hallFollow{SM8750_KEYBOARD_SERVICE, "erhai-keyboard-hall"};   // 0: the cover is closed
    static void irqThread(void *context, wait_result_t);
    static void displayPowerChanged(void *context, int state);
    static void sleepChanged(void *context, int);
    static void displayPublished(void *context, IOService *display);
    static bool keyboardPublished(void *target, void *, IOService *service, IONotifier *);
    static IOReturn keyboardInterest(void *target, void *, UInt32 type, IOService *provider, void *arg, vm_size_t);
    static IOReturn sleepWakeEntry(void *target, void *, UInt32 type, IOService *, void *argument, vm_size_t);
    IOWorkLoop *pollLoop = nullptr;
    IOTimerEventSource *pollTimer = nullptr;
    bool pollAdded = false;
    bool shouldSleep() const {
        return displayFollow.dark() || hallFollow.dark() || __atomic_load_n(&systemAsleep, __ATOMIC_ACQUIRE) != 0;
    }
    bool irqHwArmed() const { return interrupt.regs && (interrupt.regs[2] & sm8750irq::tlmm::kCfgEnable) != 0; }
    void updateLidFromKeyboard(IOService *kb);
    bool ackPendingSleep();
    bool checkFirmwareAlive();
    bool reloadCascadeFirmware(bool allowDark = false);
    bool armGestureMode(uint8_t &ackOut);
    GestureReadResult readGestureFrame(uint8_t &idOut, uint8_t &codeOut);
    bool requestScreenWake();
    void platformPreSleep();
    void platformPostResume();
    void publishDoubleTapProps();
    void publishSleepTraceProps();
    uint32_t serviceStep();
    void waitWorker(volatile uint32_t *event, uint32_t seen, uint32_t waitMs);
    static void pollTick(OSObject *owner, IOTimerEventSource *timer);
    uint64_t edges = 0;
    uint32_t badChecksums = 0, watchdogReports = 0;
    PatRotation rotation{};
    bool contactsDown = false;
    ErhaiPenService *pen=nullptr;
    erhaitouch::stylus::PenTracker penTracker{};
    erhaitouch::stylus::PenRange penRange{};
    uint32_t penWanted=0;
    uint8_t penApplied=0;
    bool penKnown=false;
    uint32_t penAngle=0;
    uint64_t spiReadCount = 0, spiReadTotalUs = 0;
    uint32_t spiReadMaxUs = 0;
    uint64_t reportFrame = ~0ull;   // the bus's last frame when the last good report had been read
    uint64_t penFrames = 0;
    uint32_t penReleases = 0, penIdFrames = 0, penBadChecksums = 0;

    // Native multi-touch screen and dev-only injection
    // (lenzhang/UniXNU-xiaomipad8pro@ba3f4c833e93e47a319d8a6668f6b2baf06d4311).
    bool injectEnabled = false;
    static constexpr uint32_t injectPeriodMs = 2;   // the panel reports a finger 500 to 542 times a second (#1190)
    TouchScreen screen{"ErhaiTouch", "NT36536 Touch Screen", "ErhaiTouchScreen"};

    // Dev-only touch frame injection (allocated dynamically when erhai-touch-inject=1).
    IOLock *injectLock = nullptr;
    InjectScript *injectNext = nullptr, *injectPlay = nullptr;
    volatile uint32_t injectPending = 0;
    uint32_t injectPlayed = 0, injectRefused = 0;
    char injectStatus[160] = "none";

    bool applyPenScan(){return applyPenScan(uint8_t(__atomic_load_n(&penWanted,__ATOMIC_ACQUIRE)));}
    bool applyPenScan(uint8_t wanted){
        if(!penKnown)__atomic_store_n(&penApplied,erhaitouch::stylus::kPenTypeOff,__ATOMIC_RELAXED);
        const uint8_t current=__atomic_load_n(&penApplied,__ATOMIC_RELAXED);
        if(current && current!=wanted)releasePen();
        // Stock nvt_enable_pen_mode sends the target 0x7f sub-command directly in one transaction.
        const bool ok=erhaitouch::stylus::scanModeCommand(wanted,
            [&](uint16_t command){nt36536_write_word(&spi,NT36536_HOST_COMMAND,command,2);},
            [&](){uint8_t value;nt36536_read(&spi,NT36536_HOST_COMMAND,&value,1);return value;},
            [](unsigned ms){IOSleep(ms);});
        penKnown=true;
        const uint8_t applied=ok?wanted:current;
        if(ok)__atomic_store_n(&penApplied,applied,__ATOMIC_RELAXED);
        setProperty("ErhaiPenType",uint64_t(applied),32);
        setProperty("ErhaiPenScanError",!ok);
        if(!applied)releasePen();
        return ok;
    }
    bool releasePen(){
        penRange.near=false;
        return penTracker.leave([this](const erhaitouch::stylus::PenEvent &e){if(pen)pen->post(e);});
    }
    void movePen(const erhaitouch::stylus::PenSample &sensor){
        if(!penRange.near)penAngle=__atomic_load_n(&rotation.requested,__ATOMIC_RELAXED);
        penRange.frame(nowMs());
        __atomic_add_fetch(&penFrames,1u,__ATOMIC_RELAXED);
        if(!pen)return;
        sm8750_cpu_input_boost();sm8750_gpu_input_boost();sm8750_display_input();
        penTracker.frame(erhaitouch::stylus::mapPen(sensor,penAngle),penRange.lastMs,pen->doubleClickMs(),
                         [this](const erhaitouch::stylus::PenEvent &e){pen->post(e);});
    }
    static bool eventServicePublished(void *target, void *, IOService *service, IONotifier *);
    void publishNativeProps();
    void processContacts(const InjectPoint *pts, unsigned count);
    void cancelAllTouches();
    void playInject();
    void kickWorker() {
        if (irqPin.ok) sm8750irq::kick(&irqPin.s->gen[irqPin.slot]);
        else if (pollAdded && pollTimer && !__atomic_load_n(&stopping, __ATOMIC_ACQUIRE))
            pollTimer->setTimeoutMS(1);
    }
    IOReturn requestRotation(uint64_t degrees);
    static bool readFailed(const char *stage, const uint8_t *data, size_t length) {
        char hex[3*38 + 1]{};
        size_t used = 0;
        for (size_t n = 0; n < length && used + 3 < sizeof(hex); ++n)
            used += snprintf(hex + used, sizeof(hex) - used, "%02x ", data[n]);
        IOLog("ErhaiTouch: %s failed, raw RX %s\n", stage, hex);
        return false;
    }
    void dumpPins() const {
        constexpr const char *names[] = {"MISO","MOSI","CLK","CS"};
        for (unsigned n = 0; n < 4; ++n) logPin(spi.pin[n], miso + n, names[n]);
        logPin(interrupt, irq, "IRQ");
        Pin reset{};
        reset.open(panelReset, true);
        logPin(reset, panelReset, "panel RESET_N");
        OSSafeReleaseNULL(reset.map);
    }
    bool download(const uint8_t *image, bool allowDark = false);
    bool report();
    void releaseBus();

public:
    void nativeStatus(char *out, size_t size);
    void injectStatusLine(char *out, size_t size);
    int injectWrite(const char *text, unsigned len);
    bool getDoubleTapEnabled() const { return __atomic_load_n(&doubleTapEnabled, __ATOMIC_ACQUIRE) != 0; }
    uint32_t getDoubleTapMode() const { return requestedMode(); }
    void setDoubleTapEnabled(uint32_t next);
    IOReturn setProperties(OSObject *properties) override;
    IOReturn callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2,
                                  void *p3, void *p4) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
};
OSDefineMetaClassAndStructors(ErhaiTouchHID, IOService)

namespace {
ErhaiTouchHID *volatile gTouch = nullptr;
struct sysctl_oid gOidTouchNative{}, gOidTouchInject{}, gOidDoubleTapWake{};
bool gRegisteredNative = false, gRegisteredInject = false, gRegisteredDoubleTap = false;

int sysctlTouchNative(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
    ErhaiTouchHID *t = __atomic_load_n(&gTouch, __ATOMIC_ACQUIRE);
    if (!t) return ENOENT;
    char line[1024];
    t->nativeStatus(line, sizeof(line));
    return SYSCTL_OUT(req, line, strlen(line) + 1);
}

int sysctlTouchDoubleTapWake(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req) {
    ErhaiTouchHID *t = __atomic_load_n(&gTouch, __ATOMIC_ACQUIRE);
    if (!t) return ENOENT;
    int value = int(t->getDoubleTapMode());
    const int err = sysctl_handle_int(oidp, &value, 0, req);
    if (err || !req->newptr) return err;
    if (value < 0 || value > 2) return EINVAL;
    t->setDoubleTapEnabled(uint32_t(value));
    return 0;
}

int sysctlTouchInject(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
    ErhaiTouchHID *t = __atomic_load_n(&gTouch, __ATOMIC_ACQUIRE);
    if (!t) return ENOENT;
    char line[320];
    t->injectStatusLine(line, sizeof(line));
    int e = SYSCTL_OUT(req, line, strlen(line) + 1);
    if (e || !req->newptr) return e;
    const size_t len = req->newlen;
    if (!len || len >= kInjectMaxText) return EINVAL;
    char *text = static_cast<char *>(IOMallocZeroData(kInjectMaxText));
    if (!text) return ENOMEM;
    e = SYSCTL_IN(req, text, len);
    if (!e) e = t->injectWrite(text, unsigned(len));
    IOFreeData(text, kInjectMaxText);
    return e;
}

void registerOid(struct sysctl_oid &oid, const char *name, int kind, const char *fmt,
                 int (*handler)(struct sysctl_oid *, void *, int, struct sysctl_req *), const char *descr) {
    oid = {};
    oid.oid_parent = &sysctl__machdep_children;
    oid.oid_number = OID_AUTO;
    oid.oid_kind = kind;
    oid.oid_name = name;
    oid.oid_handler = handler;
    oid.oid_fmt = fmt;
    oid.oid_descr = descr;
    oid.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&oid);
}

void registerTouchSysctls(ErhaiTouchHID *t, bool inject) {
    __atomic_store_n(&gTouch, t, __ATOMIC_RELEASE);
    if (!gRegisteredNative) {
        registerOid(gOidTouchNative, "erhai_touch_native",
                    int(CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_OID2), "A", sysctlTouchNative,
                    "ErhaiTouch native touch screen status");
        gRegisteredNative = true;
    }
    if (!gRegisteredDoubleTap) {
        registerOid(gOidDoubleTapWake, "erhai_touch_double_tap_wake",
                    int(CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_OID2), "I", sysctlTouchDoubleTapWake,
                    "ErhaiTouch Phase 1 display-off double-tap wake (0=off, 1=on)");
        gRegisteredDoubleTap = true;
    }
    if (inject && !gRegisteredInject) {
        registerOid(gOidTouchInject, "erhai_touch_inject",
                    int(CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_OID2), "A", sysctlTouchInject,
                    "DEV ONLY (erhai-touch-inject=1): root writes a keyframe touch script");
        gRegisteredInject = true;
    }
}

void unregisterTouchSysctls() {
    __atomic_store_n(&gTouch, nullptr, __ATOMIC_RELEASE);
    if (gRegisteredInject) { sysctl_unregister_oid(&gOidTouchInject); gRegisteredInject = false; }
    if (gRegisteredDoubleTap) { sysctl_unregister_oid(&gOidDoubleTapWake); gRegisteredDoubleTap = false; }
    if (gRegisteredNative) { sysctl_unregister_oid(&gOidTouchNative); gRegisteredNative = false; }
}
}  // namespace

void ErhaiTouchHID::publishNativeProps() {
    char uuid[40]{};
    bool published = false;
    if (screen.lock) {
        IOLockLock(screen.lock);
        strlcpy(uuid, screen.uuid.uuid, sizeof(uuid));
        published = screen.device != nullptr;
        IOLockUnlock(screen.lock);
    }
    setProperty("ErhaiTouchNativePublished", published);
    setProperty("ErhaiTouchNativeDriver", screen.eventDriver);
    setProperty("ErhaiTouchNativeDisplayUUID", uuid[0] ? uuid : "none");
    setProperty("ErhaiTouchNativeUUIDOnService", uint64_t(screen.uuidOnService >= 0 ? screen.uuidOnService : 0), 32);
    setProperty("ErhaiTouchNativeDisplayIntegrated", screen.displayIntegrated == 1);
    setProperty("ErhaiTouchNativeBuiltIn", screen.builtIn == 1);
    setProperty("ErhaiTouchNativeCollectionDispatch", screen.collection == 1);
    setProperty("ErhaiTouchNativeReports", uint64_t(screen.router.reports), 64);
    setProperty("ErhaiTouchNativeSent", uint64_t(__atomic_load_n(&screen.sent, __ATOMIC_RELAXED)), 64);
    setProperty("ErhaiTouchNativeErrors", uint64_t(__atomic_load_n(&screen.errors, __ATOMIC_RELAXED)), 64);
    setProperty("ErhaiTouchNativeDowns", uint64_t(screen.router.downs), 64);
    setProperty("ErhaiTouchNativeUps", uint64_t(screen.router.ups), 64);
    setProperty("ErhaiTouchNativeCancels", uint64_t(screen.router.cancels), 64);
    setProperty("ErhaiTouchNativePalms", uint64_t(screen.router.palms), 64);
    setProperty("ErhaiTouchNativeMaxFingers", uint64_t(screen.router.maxFingers), 64);
    setProperty("ErhaiTouchInjectEnabled", injectEnabled);
    if (injectEnabled) {
        setProperty("ErhaiTouchInjectPlayed", uint64_t(injectPlayed), 64);
        setProperty("ErhaiTouchInjectRefused", uint64_t(injectRefused), 64);
        setProperty("ErhaiTouchInjectStatus", injectStatus);
    }
}

bool ErhaiTouchHID::eventServicePublished(void *target, void *, IOService *service, IONotifier *) {
    auto *self = static_cast<ErhaiTouchHID *>(target);
    if (self->screen.adopt(service)) self->publishNativeProps();
    return true;
}

void ErhaiTouchHID::displayPublished(void *context, IOService *display) {
    auto *self = static_cast<ErhaiTouchHID *>(context);
    if (!self || __atomic_load_n(&self->stopping, __ATOMIC_ACQUIRE)) return;
    if (self->screen.displayed(display)) self->kickWorker();
}

void ErhaiTouchHID::nativeStatus(char *out, size_t size) {
    char uuid[40]{};
    bool published = false;
    if (screen.lock) {
        IOLockLock(screen.lock);
        strlcpy(uuid, screen.uuid.uuid, sizeof(uuid));
        published = screen.device != nullptr;
        IOLockUnlock(screen.lock);
    }
    snprintf(out, size,
             "published=%u driver=%s dispint=%d builtin=%d collection=%d usage=%#x/%#x "
             "uuid=%s uuidservice=%d reports=%u sent=%u errors=%u dropped=%u "
             "downs=%u ups=%u cancels=%u palms=%u full=%u maxfingers=%u "
             "phase=%u wakes=%u reloads=%u skips=%u drained=%u "
             "irqlive=%u irqarmed=%u irqlatched=%u gpiolvl=%u intrcfg=%#x edges=%llu badcsum=%u "
             "dtwe=%u dtwarm=%u dtwlid=%u dtwatt=%u dtwok=%u dtwfail=%u dtwdis=%u "
             "dtwirq=%u dtwid=%u dtwcode=%u dtwother=%u dtwcsum=%u dtwwake=%u dtwwok=%u dtwwfail=%u dtwdup=%u dtwack=%#x "
             "pentype=%u penframes=%llu penrel=%u penf0=%u penbad=%u pengap=%u penlost=%u "
             "spidma=%u spierr=%u",
             published ? 1u : 0u, screen.eventDriver, screen.displayIntegrated, screen.builtIn, screen.collection,
             screen.usagePage, screen.usage, uuid[0] ? uuid : "none", screen.uuidOnService,
             screen.router.reports,
             __atomic_load_n(&screen.sent, __ATOMIC_RELAXED), __atomic_load_n(&screen.errors, __ATOMIC_RELAXED),
             __atomic_load_n(&screen.dropped, __ATOMIC_RELAXED), screen.router.downs, screen.router.ups,
             screen.router.cancels, screen.router.palms, screen.router.full, screen.router.maxFingers,
             unsigned(wakeState.phase), wakeState.wakes, wakeState.reloads,
             wakeState.aliveSkips, wakeState.drainedFrames,
             irqPin.live() ? 1u : 0u, irqHwArmed() ? 1u : 0u,
             (irqPin.ok && irqPin.latched()) ? 1u : 0u,
             interrupt.regs ? (interrupt.regs[1] & 1u) : 0u,
             interrupt.regs ? interrupt.regs[2] : 0u,
             (unsigned long long)edges, badChecksums,
             __atomic_load_n(&doubleTapEnabled, __ATOMIC_ACQUIRE) ? 1u : 0u,
             wakeState.gestureArmed() ? 1u : 0u,
             __atomic_load_n(&lidOpen, __ATOMIC_ACQUIRE) ? 1u : 0u,
             wakeState.doubleTap.armAttempts, wakeState.doubleTap.armSuccesses,
             wakeState.doubleTap.armFailures, wakeState.doubleTap.disarms,
             wakeState.doubleTap.gestureIrqs, unsigned(wakeState.doubleTap.lastGestureId),
             unsigned(wakeState.doubleTap.lastGestureCode), wakeState.doubleTap.nonDoubleTapIds,
             wakeState.doubleTap.checksumRejects, wakeState.doubleTap.wakeRequests,
             wakeState.doubleTap.wakeSuccesses, wakeState.doubleTap.wakeFailures,
             wakeState.doubleTap.wakeDeduped, unsigned(wakeState.doubleTap.lastArmAck),
             unsigned(__atomic_load_n(&penApplied, __ATOMIC_RELAXED)),
             (unsigned long long)__atomic_load_n(&penFrames, __ATOMIC_RELAXED),
             __atomic_load_n(&penReleases, __ATOMIC_RELAXED),
             __atomic_load_n(&penIdFrames, __ATOMIC_RELAXED),
             __atomic_load_n(&penBadChecksums, __ATOMIC_RELAXED), penRange.longestGapMs, penRange.lost,
             spi.running ? 1u : 0u, spi.errors);
}

void ErhaiTouchHID::injectStatusLine(char *out, size_t size) {
    snprintf(out, size, "inject=%u period_ms=%u played=%u refused=%u last=\"%s\"",
             injectEnabled ? 1u : 0u, injectPeriodMs, injectPlayed, injectRefused, injectStatus);
}

int ErhaiTouchHID::injectWrite(const char *text, unsigned len) {
    if (!injectEnabled || !injectLock || !injectNext || !irqPin.ok) return ENOTSUP;
    IOLockLock(injectLock);
    const unsigned err = injectParse(text, len, sm8750touchboard::panel_width, sm8750touchboard::panel_height, *injectNext);
    if (!err) __atomic_store_n(&injectPending, 1u, __ATOMIC_RELEASE);
    const unsigned segments = injectNext->count, ms = injectNext->totalMs;
    IOLockUnlock(injectLock);
    if (err) {
        snprintf(injectStatus, sizeof(injectStatus), "parse error at char %u", err);
        return EINVAL;
    }
    IOLog("ErhaiTouch: inject queued %u segments (%u ms)\n", segments, ms);
    kickWorker();
    return 0;
}

void ErhaiTouchHID::cancelAllTouches() {
    contactsDown = false;
    if (screen.cancel()) publishNativeProps();
}

void ErhaiTouchHID::processContacts(const InjectPoint *pts, unsigned count) {
    unsigned mask = 0;
    NativeContact nc[10];
    unsigned outCount = 0;
    for (unsigned i = 0; i < count && outCount < 10; ++i) {
        const unsigned id = pts[i].id;
        if (!id || id > 10 || (mask & (1u << (id - 1)))) continue;
        mask |= 1u << (id - 1);
        nc[outCount++] = NativeContact{uint8_t(id), pts[i].palm, pts[i].px, pts[i].py};
    }
    contactsDown = outCount != 0;
    if (penRange.near) {
        if (screen.hold(outCount)) publishNativeProps();
        return;
    }
    if (outCount) { sm8750_cpu_input_boost(); sm8750_gpu_input_boost(); sm8750_display_input(); }
    if (screen.update(nc, outCount, height, width)) publishNativeProps();
}

void ErhaiTouchHID::playInject() {
    IOLockLock(injectLock);
    *injectPlay = *injectNext;
    __atomic_store_n(&injectPending, 0u, __ATOMIC_RELEASE);
    IOLockUnlock(injectLock);

    const char *why = (shouldSleep() || wakeState.asleep()) ? "display asleep or cover closed"
                    : (recoveryPending || wakeState.reloading()) ? "firmware recovery pending"
                    : wakeState.phase != WakePhase::Active ? "touch wake state not active"
                    : (irqPin.live() && !irqHwArmed()) ? "touch GPIO162 interrupt not armed"
                    : !screen.device ? "native touch screen not published"
                    : contactsDown ? "a finger is on the panel"
                    : !nativeIdle(screen.router) ? "a touch is active" : nullptr;
    if (why) {
        ++injectRefused;
        snprintf(injectStatus, sizeof(injectStatus), "refused %u: %s", injectRefused, why);
        publishNativeProps();
        IOLog("ErhaiTouch: inject %s\n", injectStatus);
        return;
    }

    const InjectScript &sc = *injectPlay;
    const uint32_t downsBefore = screen.router.downs, upsBefore = screen.router.ups;
    const uint32_t cancelsBefore = screen.router.cancels;
    const uint32_t sentBefore = __atomic_load_n(&screen.sent, __ATOMIC_RELAXED);
    const uint64_t t0 = nowMs();
    uint32_t frames = 0;
    InjectPoint pts[kInjectMaxContacts], first[kInjectMaxContacts];
    unsigned firstCount = 0;
    uint64_t moveAbs = 0;
    for (uint32_t t = 0;; t += injectPeriodMs) {
        if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE)) break;
        if (t > sc.totalMs) t = sc.totalMs;
        const unsigned n = injectAt(sc, t, pts);
        if (!frames) {
            firstCount = n;
            memcpy(first, pts, sizeof(InjectPoint) * n);
        } else if (!moveAbs && n && n == firstCount) {
            for (unsigned j = 0; j < n; ++j)
                if (pts[j].px != first[j].px || pts[j].py != first[j].py) { moveAbs = mach_absolute_time(); break; }
        }
        unsigned fingers = 0;
        for (unsigned j = 0; j < n; ++j) {
            if (!pts[j].pen) { pts[fingers++] = pts[j]; continue; }
            using namespace erhaitouch::stylus;
            movePen({{kPanelH - 1 - 10 * pts[j].py, 10 * pts[j].px},
                     {uint8_t(pts[j].pressure ? kTip : 0), pts[j].pressure, 0, 0}});
        }
        if (penRange.expire(nowMs())) releasePen();
        processContacts(pts, fingers);
        ++frames;
        if (t >= sc.totalMs) break;
        // Pace synthetic keyframes to script timestamps (lenzhang/UniXNU-xiaomipad8pro@ba3f4c8).
        const uint64_t due = t0 + t + injectPeriodMs, cur = nowMs();
        if (due > cur) IOSleep(uint32_t(due - cur));
    }
    // Ensure every injected finger lifts cleanly after the final segment (lenzhang/UniXNU-xiaomipad8pro@ba3f4c8).
    for (unsigned k = 0; k < 4 && (contactsDown || !nativeIdle(screen.router)); ++k) {
        if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE)) break;
        IOSleep(injectPeriodMs);
        processContacts(nullptr, 0);
        ++frames;
    }
    ++injectPlayed;
    // move_abs: mach_absolute_time() just before the first frame whose contacts moved from the script's first frame went to HID
    // (0: nothing moved), the start of a touch-to-display latency sample (userland/bench touchlat).
    snprintf(injectStatus, sizeof(injectStatus),
             "played %u: %u frames in %llu ms; reports=%u downs=%u ups=%u cancels=%u move_abs=%llu",
             injectPlayed, frames, (unsigned long long)(nowMs() - t0),
             __atomic_load_n(&screen.sent, __ATOMIC_RELAXED) - sentBefore,
             screen.router.downs - downsBefore, screen.router.ups - upsBefore, screen.router.cancels - cancelsBefore,
             (unsigned long long)moveAbs);
    publishNativeProps();
    IOLog("ErhaiTouch: inject %s\n", injectStatus);
}

IOReturn ErhaiTouchHID::requestRotation(uint64_t degrees) {
    if (degrees > 270 || !pat_valid(degrees)) return kIOReturnBadArgument;
    lockForArbitration();
    bool published = setProperty(PAT_PROPERTY, degrees, 32);
    if (published) pat_request(&rotation, degrees);
    unlockForArbitration();
    return published ? kIOReturnSuccess : kIOReturnNoMemory;
}

void ErhaiTouchHID::setDoubleTapEnabled(uint32_t next) {
    const bool on = next != 0;
    const uint32_t prev = __atomic_exchange_n(&doubleTapEnabled, next, __ATOMIC_ACQ_REL);
    setProperty("ErhaiDoubleTapMode", uint64_t(next), 32);
    setProperty("ErhaiDoubleTapWake", on);
    if (prev != next) {
        IOLog("ErhaiTouch: double-tap wake %s\n", on ? "enabled" : "disabled");
        kickWorker();
    }
}

IOReturn ErhaiTouchHID::setProperties(OSObject *properties) {
    auto *dict = OSDynamicCast(OSDictionary, properties);
    if (dict && dict->getObject("ErhaiDoubleTapWake")) {
        if (dict->getCount() != 1) return kIOReturnBadArgument;
        OSObject *obj = dict->getObject("ErhaiDoubleTapWake");
        uint32_t on = 0;
        if (auto *b = OSDynamicCast(OSBoolean, obj)) {
            on = b->isTrue();
        } else if (auto *n = OSDynamicCast(OSNumber, obj)) {
            const uint64_t v = n->unsigned64BitValue();
            if (v > 2) return kIOReturnBadArgument;
            on = uint32_t(v);
        } else {
            return kIOReturnBadArgument;
        }
        if (callerPrivilege(current_task()) == CallerPrivilege::None) return kIOReturnNotPrivileged;
        if (on && shouldSleep()) return kIOReturnNotReady;
        setDoubleTapEnabled(on);
        return kIOReturnSuccess;
    }
    if(dict && dict->getObject("ErhaiPenType")){
        auto *type=OSDynamicCast(OSNumber,dict->getObject("ErhaiPenType"));
        if(!type || dict->getCount()!=1)return kIOReturnBadArgument;
        const uint64_t v=type->unsigned64BitValue();
        if(v>erhaitouch::stylus::kPenTypeMax)return kIOReturnBadArgument;
        if(callerPrivilege(current_task())==CallerPrivilege::None)return kIOReturnNotPrivileged;
        __atomic_store_n(&penWanted,uint32_t(v),__ATOMIC_RELEASE);
        kickWorker();
        return kIOReturnSuccess;
    }
    // ErhaiPen says when the pen is in hand. Its scan needs the panel at 120 Hz: a still picture leaves it there meanwhile, and
    // erhai-panel-rate, which hears of it here, takes it there.
    if(auto *inUse=OSDynamicCast(OSBoolean,dict ? dict->getObject(PEN_IN_USE) : nullptr)){
        if(dict->getCount()!=1)return kIOReturnBadArgument;
        if(callerPrivilege(current_task())==CallerPrivilege::None)return kIOReturnNotPrivileged;
        setProperty(PEN_IN_USE,inUse);
        OSDictionary *match=serviceMatching("Sm8750Dpu");
        IOService *display=match ? copyMatchingService(match) : nullptr;
        OSSafeReleaseNULL(match);
        if(display)display->callPlatformFunction(kSm8750DpuSteadyFunction,false,reinterpret_cast<void *>(uintptr_t(inUse->isTrue())),nullptr,nullptr,nullptr);
        OSSafeReleaseNULL(display);
        messageClients(kIOMessageServicePropertyChange,const_cast<char *>(PEN_IN_USE));
        return kIOReturnSuccess;
    }
    auto *value = dict ? dict->getObject(PAT_PROPERTY) : nullptr;
    if (!value) return IOService::setProperties(properties);
    auto *number = OSDynamicCast(OSNumber, value);
    if (!number || dict->getCount() != 1) return kIOReturnBadArgument;
    if (callerPrivilege(current_task()) == CallerPrivilege::None) return kIOReturnNotPrivileged;
    return requestRotation(number->unsigned64BitValue());
}

IOReturn ErhaiTouchHID::callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2,
                                             void *p3, void *p4) {
    if (name && name->isEqualTo(PAT_FUNCTION)) return requestRotation(reinterpret_cast<uintptr_t>(p1));
    if (name && name->isEqualTo("IOPlatformSleepAction")) {
        platformPreSleep();
        return kIOReturnSuccess;
    }
    if (name && name->isEqualTo("IOPlatformWakeAction")) {
        platformPostResume();
        return kIOReturnSuccess;
    }
    return IOService::callPlatformFunction(name, wait, p1, p2, p3, p4);
}

bool ErhaiTouchHID::download(const uint8_t *image, bool allowDark) {
    // The active GOP panel owns the rails and the shared reset GPIO (nt36536.c msleep(500)).
    IOSleep(NT36536_SETTLE_MS);
    const uint64_t dlStartMs = nowMs();
    if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&systemAsleep, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&inPlatformSleep, __ATOMIC_ACQUIRE) ||
        (!allowDark && __atomic_load_n(&displayDark, __ATOMIC_ACQUIRE)))
        return false;
    nt36536_start start{};
    while (start.step != NT36536_STARTED)
        if (const unsigned ms = nt36536_start_step(&spi, image, &start)) IOSleep(ms);
    const nt36536_trim &trim = start.trim;
    const uint8_t *id = trim.id, *info = start.reply.bytes;
    IOLog("ErhaiTouch: trim %02x %02x %02x %02x %02x %02x\n", id[0],id[1],id[2],id[3],id[4],id[5]);
    if (start.failed) {
        IOLog("ErhaiTouch: trim prefix RX %02x %02x; GPIO48..51 high mask=%x low mask=%x output mismatch=%x\n",
              trim.address_rx, trim.dummy_rx, start.levels.high, start.levels.low, start.levels.mismatched);
        return readFailed(start.failed, info, start.reply.length);
    }
    bootFwVer = info[0];
    wide = nt36536_wide_contacts(info);
    IOLog("ErhaiTouch: firmware %02x, %u-bit coordinates (%llu ms)\n",
          info[0], wide ? 16 : 12, (unsigned long long)(nowMs() - dlStartMs));
    IOSleep(35);
    nt36536_write_word(&spi,NT36536_HOST_COMMAND,0x017b,2);
    uint8_t state = 0xff;
    for (unsigned n=0; n<10; ++n) { IOSleep(10); nt36536_read(&spi,NT36536_HOST_COMMAND,&state,1); if (!state) {penKnown=false;applyPenScan();return true;} }
    return readFailed("pen mailbox", &state, 1);
}

bool ErhaiTouchHID::report() {
    uint8_t frame[120];
    // Touch contacts + checksum occupy bytes 0..64; read the 120-byte tail only while pen scan is active.
    const bool penActive = __atomic_load_n(&penApplied, __ATOMIC_RELAXED) != 0;
    const unsigned frameBytes = penActive ? sizeof(frame) : NT36536_TOUCH_BYTES;
    const uint64_t t0 = mach_absolute_time();
    if (spi.frames != reportFrame || !touch_spi_engine(&spi, NT36536_REPORT & 0x7f, nullptr, frame, frameBytes))
        nt36536_read(&spi, NT36536_REPORT, frame, frameBytes);
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
    const uint32_t readUs = uint32_t(ns / 1000);
    ++spiReadCount;
    spiReadTotalUs += readUs;
    if (readUs > spiReadMaxUs) spiReadMaxUs = readUs;
    if (spiReadCount == 1 || (spiReadCount & 63u) == 0) {
        setProperty("TouchSpiReadMeanUs", uint64_t(spiReadTotalUs / spiReadCount), 32);
        setProperty("TouchSpiReadMaxUs", uint64_t(spiReadMaxUs), 32);
    }
    watchdogReports = nt36536_watchdog_report(frame) ? watchdogReports + 1 : 0;
    if (nt36536_recovery_report(frame) || watchdogReports >= NT36536_WATCHDOG_REPORTS) {
        watchdogReports = 0;
        recoveryPending = true;
        releasePen();
        cancelAllTouches();
        return false;
    }
    // Validate the 65-byte touch half before parsing fingers or pen (yzddmr6/linux-sm8750@e87020348141
    // drivers/input/touchscreen/nt36536/nt36536.c:892-898, 1006).
    if (!nt36536_touch_checksum_ok(frame)) {
        ++badChecksums;
        return true;
    }
    reportFrame = spi.frames;
    if(penActive){
        const uint8_t penId = frame[65];
        erhaitouch::stylus::PenSample sample;
        const auto kind = erhaitouch::stylus::decodePen(frame, sizeof(frame), sample);
        if (kind == erhaitouch::stylus::PenDecode::Sample) {
            movePen(sample);
        } else if (kind == erhaitouch::stylus::PenDecode::Release) {
            if (releasePen()) __atomic_add_fetch(&penReleases, 1u, __ATOMIC_RELAXED);
        } else if (penId == 0xf0) {
            __atomic_add_fetch(&penIdFrames, 1u, __ATOMIC_RELAXED);
        } else if (penId == 0x01) {
            __atomic_add_fetch(&penBadChecksums, 1u, __ATOMIC_RELAXED);
        }
    }
    nt36536_contact contacts[NT36536_MAX_CONTACTS];
    InjectPoint pts[NT36536_MAX_CONTACTS];
    const unsigned count = nt36536_contacts(frame, wide, width, height, contacts);
    for (unsigned i = 0; i < count; ++i) pts[i] = InjectPoint{contacts[i].id, false, contacts[i].x, contacts[i].y};
    processContacts(pts, count);
    return true;
}

void ErhaiTouchHID::displayPowerChanged(void *context, int state) {
    auto *t = static_cast<ErhaiTouchHID *>(context);
    const uint32_t dark = state == sm8750display::kOff ? 1u : 0u;
    if (!t || __atomic_load_n(&t->stopping, __ATOMIC_ACQUIRE)) return;
    if (__atomic_exchange_n(&t->displayDark, dark, __ATOMIC_ACQ_REL) != dark)
        t->kickWorker();
}

void ErhaiTouchHID::sleepChanged(void *context, int) {
    auto *t = static_cast<ErhaiTouchHID *>(context);
    if (!__atomic_load_n(&t->stopping, __ATOMIC_ACQUIRE)) t->kickWorker();
}

void ErhaiTouchHID::updateLidFromKeyboard(IOService *kb) {
    uint32_t open = 0;
    if (kb) {
        OSObject *prop = kb->copyProperty("erhai-keyboard-hall");
        if (auto *n = OSDynamicCast(OSNumber, prop)) open = n->unsigned32BitValue() == 1 ? 1u : 0u;
        else if (auto *b = OSDynamicCast(OSBoolean, prop)) open = b->isTrue() ? 1u : 0u;
        OSSafeReleaseNULL(prop);
    }
    if (__atomic_exchange_n(&lidOpen, open, __ATOMIC_ACQ_REL) != open) {
        setProperty("ErhaiDoubleTapLidOpen", open != 0);
        kickWorker();
    }
}

bool ErhaiTouchHID::keyboardPublished(void *target, void *, IOService *service, IONotifier *) {
    auto *self = static_cast<ErhaiTouchHID *>(target);
    if (!self || !service || __atomic_load_n(&self->stopping, __ATOMIC_ACQUIRE) || !self->lidLock) return true;
    IOLockLock(self->lidLock);
    const bool adopt = !self->keyboardService;
    if (adopt) {
        service->retain();
        self->keyboardService = service;
        self->keyboardInterestNotifier = service->registerInterest(gIOGeneralInterest, &ErhaiTouchHID::keyboardInterest, self, nullptr);
    }
    IOLockUnlock(self->lidLock);
    if (adopt) self->updateLidFromKeyboard(service);
    return true;
}

IOReturn ErhaiTouchHID::keyboardInterest(void *target, void *, UInt32 type, IOService *provider, void *arg, vm_size_t) {
    auto *self = static_cast<ErhaiTouchHID *>(target);
    if (!self || __atomic_load_n(&self->stopping, __ATOMIC_ACQUIRE)) return kIOReturnSuccess;
    if (type == kIOMessageServicePropertyChange) {
        const char *name = static_cast<const char *>(arg);
        if (name && !strcmp(name, "erhai-keyboard-hall")) self->updateLidFromKeyboard(provider);
        return kIOReturnSuccess;
    }
    if (type == kIOMessageServiceIsTerminated) {
        if (__atomic_exchange_n(&self->lidOpen, 0u, __ATOMIC_ACQ_REL) != 0u) {
            self->setProperty("ErhaiDoubleTapLidOpen", false);
            self->kickWorker();
        }
        return kIOReturnSuccess;
    }
    return kIOReturnUnsupported;
}

IOReturn ErhaiTouchHID::sleepWakeEntry(void *target, void *, UInt32 type, IOService *, void *argument, vm_size_t) {
    auto *self = static_cast<ErhaiTouchHID *>(target);
    auto *note = static_cast<IOPowerStateChangeNotification *>(argument);
    if (__atomic_load_n(&self->stopping, __ATOMIC_ACQUIRE)) return kIOReturnSuccess;
    if (type != kIOMessageSystemWillSleep && type != kIOMessageSystemWillNotSleep &&
        type != kIOMessageSystemHasPoweredOn) return kIOReturnSuccess;
    if (!self->screen.lock) return kIOReturnSuccess;
    void *stale = nullptr;
    const bool sleeping = type == kIOMessageSystemWillSleep;
    // screen.open() succeeds before registering sleep interest. Serialize the
    // power token and trace, never hold this lock during I/O or an acknowledgement.
    IOLockLock(self->screen.lock);
    if (sleeping) {
        self->sleepTrace.recordWillSleep(traceMs());
        if ((self->irqPin.ok || self->pollAdded) && note && note->powerRef) {
            stale = self->pendingSleepRef;
            self->pendingSleepRef = note->powerRef;
            note->returnValue = 5000000;
        }
    } else {
        stale = self->pendingSleepRef;
        self->pendingSleepRef = nullptr;
        if (type == kIOMessageSystemWillNotSleep)
            self->sleepTrace.recordWillNotSleep(traceMs());
        else
            self->sleepTrace.recordHasPoweredOn(traceMs());
    }
    __atomic_store_n(&self->systemAsleep, sleeping ? 1u : 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&self->sleepTracePending, 1u, __ATOMIC_RELEASE);
    IOLockUnlock(self->screen.lock);
    if (stale) acknowledgeSleepWakeNotification(stale);
    self->kickWorker();
    return kIOReturnSuccess;
}

bool ErhaiTouchHID::ackPendingSleep() {
    if (!screen.lock) return false;
    IOLockLock(screen.lock);
    void *ref = pendingSleepRef;
    pendingSleepRef = nullptr;
    IOLockUnlock(screen.lock);
    if (!ref) return false;
    return acknowledgeSleepWakeNotification(ref) == kIOReturnSuccess;
}

bool ErhaiTouchHID::checkFirmwareAlive() {
    uint8_t resetState = 0;
    nt36536_read(&spi, NT36536_RESET_STATE, &resetState, 1);
    uint8_t fwPair[2]{};
    nt36536_read(&spi, NT36536_FIRMWARE_INFO, fwPair, sizeof(fwPair));
    return nt36536_running(resetState, fwPair[0], fwPair[1], bootFwVer);
}

bool ErhaiTouchHID::reloadCascadeFirmware(bool allowDark) {
    hwGestureArmed = false;
    IOBufferMemoryDescriptor *owned = nullptr;
    IOBufferMemoryDescriptor *img = firmware;
    if (!img) img = owned = loadImage();
    const bool ok = img && download(static_cast<const uint8_t *>(img->getBytesNoCopy()), allowDark);
    OSSafeReleaseNULL(owned);
    if (ok && irqPin.ok) irqPin.clear();
    recoveryPending = !ok;
    setProperty("TouchRecoveryFailed", !ok);
    IOLog("ErhaiTouch: cascade firmware reload %s\n", ok ? "succeeded" : "failed");
    return ok;
}

bool ErhaiTouchHID::armGestureMode(uint8_t &ackOut) {
    const auto begin = nowMs();
    const uint32_t mode = requestedMode();
    softwareArmed = mode == 2;
    hwGestureArmed = false;
    ackOut = 0xff;
    uint8_t reset = 0;
    nt36536_read(&spi, NT36536_RESET_STATE, &reset, 1);
    armReset = reset;
    armFirmware = checkFirmwareAlive() ? 1u : 0u;
    armSampledThisDark = true;
    const bool penOffOk = (penKnown && __atomic_load_n(&penApplied, __ATOMIC_RELAXED) == erhaitouch::stylus::kPenTypeOff) ||
                          applyPenScan(erhaitouch::stylus::kPenTypeOff);
    bool ok = mode && nt36536_reset_complete(reset) && penOffOk;
    // Software mode leaves normal finger scanning active. Never send 0x13 here.
    if (ok && !softwareArmed) ok = nt36536_enter_gesture_mode(&spi, &ackOut, touch_sleep_ms) != 0;
    ok = ok && mode == requestedMode() && __atomic_load_n(&displayDark, __ATOMIC_ACQUIRE) &&
         !__atomic_load_n(&inPlatformSleep, __ATOMIC_ACQUIRE) && __atomic_load_n(&lidOpen, __ATOMIC_ACQUIRE);
    hwGestureArmed = ok && !softwareArmed;
    armMs = uint32_t(nowMs() - begin);
    tap.begin(nowMs());
    return ok;
}

GestureReadResult ErhaiTouchHID::readGestureFrame(uint8_t &idOut, uint8_t &codeOut) {
    uint8_t frame[120]{};
    nt36536_read(&spi, NT36536_REPORT, frame, softwareArmed ? NT36536_TOUCH_BYTES : sizeof(frame));
    watchdogReports = nt36536_watchdog_report(frame) ? watchdogReports + 1 : 0;
    if (nt36536_recovery_report(frame) || watchdogReports >= NT36536_WATCHDOG_REPORTS) {
        watchdogReports = 0;
        recoveryPending = true;
        return GestureReadResult::Recovery;
    }
    if (softwareArmed) {
        ++softFrames;
        if (!nt36536_touch_checksum_ok(frame)) {
            tap.reject();
            return GestureReadResult::BadChecksum;
        }
        nt36536_contact pts[NT36536_MAX_CONTACTS]{};
        const unsigned count = nt36536_contacts(frame, wide, width, height, pts);
        if (count) ++softContacts;
        return tap.frame(nowMs(), count, pts[0].id, pts[0].x, pts[0].y)
            ? GestureReadResult::DoubleTap : GestureReadResult::NoWake;
    }
    const nt36536_gesture_event ev = nt36536_decode_gesture(frame);
    idOut = ev.id;
    codeOut = ev.code;
    switch (ev.status) {
    case NT36536_GESTURE_BAD_CHECKSUM:
        return GestureReadResult::BadChecksum;
    case NT36536_GESTURE_DOUBLE_TAP_MATCH:
        return GestureReadResult::DoubleTap;
    case NT36536_GESTURE_OTHER:
        return GestureReadResult::OtherId;
    default:
        return GestureReadResult::NoWake;
    }
}

bool ErhaiTouchHID::requestScreenWake() {
    if (!getDoubleTapEnabled() || !__atomic_load_n(&displayDark, __ATOMIC_ACQUIRE) ||
        !__atomic_load_n(&lidOpen, __ATOMIC_ACQUIRE) || __atomic_load_n(&inPlatformSleep, __ATOMIC_ACQUIRE))
        return false;
    if (OSDictionary *match = serviceMatching("Sm8750Policy")) {
        IOService *policy = copyMatchingService(match);
        match->release();
        if (policy) {
            const IOReturn rc = policy->callPlatformFunction("sm8750-policy-touch-wake", false,
                                                             nullptr, nullptr, nullptr, nullptr);
            policy->release();
            return rc == kIOReturnSuccess;
        }
    }
    return false;
}

// IOPlatformSleepAction (priority 40000): runs BEFORE Sm8750Dpu (50000) sends DCS 0x28/0x10.
// Sends NT36536 host command 0x13 while DSI video clock is still live, then tells XNU/DPU via sm8750_s2idle_touch_arm().
void ErhaiTouchHID::platformPreSleep() {
    s2idleTouchArmed = false;
    s2idleTouchWakeConfirmed = false;
    sm8750_s2idle_touch_arm(false);
    if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) || !configured) return;
    __atomic_store_n(&inPlatformSleep, 1u, __ATOMIC_RELEASE);
    kickWorker();
    for (unsigned i = 0; i < 1000 && __atomic_load_n(&workerBusy, __ATOMIC_ACQUIRE); ++i) {
        IOSleep(1);
    }
    if (__atomic_load_n(&workerBusy, __ATOMIC_ACQUIRE)) {
        IOLog("ErhaiTouch: PreSleep worker still busy; skipping s2idle touch arm\n");
        return;
    }
    if (wakeState.gestureWakeSent) {
        wakeState.gestureWakeSent = false;
        hwGestureArmed = false;
        tap.clear();
        if (irqPin.ok) {
            irqPin.mask();
            irqPin.clear();
        }
        const IOReturn rc = sm8750power::cancelSystemSleep("ErhaiTouch", "double-tap");
        IOLog("ErhaiTouch: PreSleep cancelled suspend for pending double-tap wake (rc=%#x)\n", rc);
        return;
    }
    const uint32_t mode = requestedMode();
    const bool open = __atomic_load_n(&lidOpen, __ATOMIC_ACQUIRE) != 0;
    const bool alreadyHwArmed = hwGestureArmed && wakeState.gestureArmed();
    hwGestureArmed = false;
    tap.clear();
    const bool eligible = (mode == 1 || mode == 2) && open && irqPin.live() && !recoveryPending;
    if (!eligible) {
        if (irqPin.ok) {
            irqPin.mask();
            irqPin.clear();
        }
        return;
    }
    releasePen();
    cancelAllTouches();
    if (irqPin.ok) {
        irqPin.mask();
        irqPin.clear();
    }
    uint8_t reset = 0;
    uint8_t ack = 0xff;
    bool ok = false;
    if (alreadyHwArmed) {
        ack = 0;
        ok = requestedMode() != 0 && __atomic_load_n(&lidOpen, __ATOMIC_ACQUIRE) != 0;
    } else {
        nt36536_read(&spi, NT36536_RESET_STATE, &reset, 1);
        const bool penOffOk = (penKnown && __atomic_load_n(&penApplied, __ATOMIC_RELAXED) == erhaitouch::stylus::kPenTypeOff) ||
                              applyPenScan(erhaitouch::stylus::kPenTypeOff);
        ok = nt36536_reset_complete(reset) && penOffOk;
        if (ok) {
            ok = nt36536_enter_gesture_mode(&spi, &ack, touch_sleep_ms) != 0;
        }
        ok = ok && requestedMode() != 0 && __atomic_load_n(&lidOpen, __ATOMIC_ACQUIRE) != 0;
    }
    if (irqPin.ok) {
        irqPin.mask();
        irqPin.clear();
    }
    if (ok) {
        s2idleTouchArmed = true;
        ++s2idleArmOk;
        sm8750_s2idle_touch_arm(true);
        IOLog("ErhaiTouch: PreSleep %s 0x13 gesture mode (mode=%u reset=%#x ack=%#x)\n",
              alreadyHwArmed ? "reusing armed" : "armed", mode, reset, ack);
    } else {
        ++s2idleArmFail;
        IOLog("ErhaiTouch: PreSleep 0x13 arm failed (mode=%u reset=%#x ack=%#x); falling back to full panel off\n",
              mode, reset, ack);
    }
    __atomic_store_n(&s2idleDiagDirty, 1u, __ATOMIC_RELEASE);
}

// IOPlatformWakeAction (priority 60000): runs BEFORE Sm8750Dpu (50000) pulses reset_gpio=98.
// Reads and verifies the 120-byte NT36536 gesture frame over TLMM SPI before panel reset wipes SRAM.
void ErhaiTouchHID::platformPostResume() {
    const bool wasArmed = s2idleTouchArmed;
    s2idleTouchArmed = false;
    s2idleTouchWakeConfirmed = false;
    if (wasArmed && !__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) && configured) {
        const int reason = sm8750_s2idle_last_reason();
        if (reason == sm8750power::kWakeTouch) {
            ++s2idleTouchWakes;
            uint8_t frame[120]{};
            nt36536_read(&spi, NT36536_REPORT, frame, sizeof(frame));
            const nt36536_gesture_event ev = nt36536_decode_gesture(frame);
            const bool open = __atomic_load_n(&lidOpen, __ATOMIC_ACQUIRE) != 0;
            const bool enabled = requestedMode() != 0;
            const bool matched = enabled && open && ev.status == NT36536_GESTURE_DOUBLE_TAP_MATCH;
            s2idleLastGestureStatus = ev.status;
            s2idleLastGestureId = ev.id;
            s2idleLastGestureCode = ev.code;
            ++wakeState.doubleTap.gestureIrqs;
            if (ev.status == NT36536_GESTURE_BAD_CHECKSUM) {
                ++wakeState.doubleTap.checksumRejects;
            } else if (ev.status == NT36536_GESTURE_OTHER) {
                ++wakeState.doubleTap.nonDoubleTapIds;
                wakeState.doubleTap.lastGestureId = ev.id;
                wakeState.doubleTap.lastGestureCode = ev.code;
            } else {
                wakeState.doubleTap.lastGestureId = ev.id;
                wakeState.doubleTap.lastGestureCode = ev.code;
            }
            if (matched) {
                ++s2idleTouchConfirmed;
                ++wakeState.doubleTap.wakeRequests;
                ++wakeState.doubleTap.wakeSuccesses;
                s2idleTouchWakeConfirmed = true;
            } else {
                ++s2idleTouchRejected;
            }
            sm8750_s2idle_touch_wake_confirm(matched);
            IOLog("ErhaiTouch: PostResume touch wake %s (status=%u id=%u flag=%u code=%u open=%u mode=%u)\n",
                  matched ? "CONFIRMED" : "REJECTED", ev.status, ev.id, ev.flag, ev.code, open ? 1u : 0u, requestedMode());
        } else {
            sm8750_s2idle_touch_wake_confirm(false);
        }
        __atomic_store_n(&s2idleDiagDirty, 1u, __ATOMIC_RELEASE);
    } else {
        sm8750_s2idle_touch_wake_confirm(false);
    }
    if (!__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) && configured) {
        // Sm8750Dpu::IOPlatformWakeAction (50000) runs next and resets/re-powers the panel, wiping SRAM.
        hwGestureArmed = false;
        tap.clear();
        wakeState.gestureWakeSent = false;
        wakeState.forceReload = true;
        if (wakeState.phase == WakePhase::GestureArmed) wakeState.phase = WakePhase::Asleep;
        recoveryPending = true;
    }
    if (irqPin.ok) {
        irqPin.mask();
        irqPin.clear();
    }
    __atomic_store_n(&inPlatformSleep, 0u, __ATOMIC_RELEASE);
    kickWorker();
    if (pollAdded && pollTimer && !__atomic_load_n(&stopping, __ATOMIC_ACQUIRE)) {
        pollTimer->setTimeoutMS(kDrainYieldMs);
    }
}

void ErhaiTouchHID::publishDoubleTapProps() {
    const auto &d = wakeState.doubleTap;
    const bool armed = wakeState.gestureArmed();
    if (armed != publishedGestureArmed || d.armSuccesses != publishedDtwArmOk ||
        d.armFailures != publishedDtwArmFail || (d.gestureIrqs != publishedDtwIrq && (!softwareArmed || d.gestureIrqs % 32 == 1 || tap.pending || tap.blocked)) ||
        d.wakeRequests != publishedDtwWakeReq) {
        publishedGestureArmed = armed;
        setProperty("ErhaiDoubleTapReset", uint64_t(armReset), 32);
        setProperty("ErhaiDoubleTapFirmwareAlive", uint64_t(armFirmware), 32);
        setProperty("ErhaiDoubleTapArmMs", uint64_t(armMs), 32);
        setProperty("ErhaiDoubleTapIrqConfig", uint64_t(armConfig), 32);
        setProperty("ErhaiDoubleTapGpioLevel", uint64_t(armLevel), 32);
        setProperty("ErhaiDoubleTapLatched", uint64_t(armPending), 32);
        setProperty("ErhaiDoubleTapFrames", uint64_t(softFrames), 32);
        setProperty("ErhaiDoubleTapContacts", uint64_t(softContacts), 32);
        setProperty("ErhaiDoubleTapTaps", uint64_t(tap.taps), 32);
        setProperty("ErhaiDoubleTapRejected", uint64_t(tap.rejects), 32);
        publishedDtwArmOk = d.armSuccesses;
        publishedDtwArmFail = d.armFailures;
        publishedDtwIrq = d.gestureIrqs;
        publishedDtwWakeReq = d.wakeRequests;
        setProperty("ErhaiDoubleTapArmed", armed);
        setProperty("ErhaiDoubleTapArmOk", uint64_t(d.armSuccesses), 32);
        setProperty("ErhaiDoubleTapArmFail", uint64_t(d.armFailures), 32);
        setProperty("ErhaiDoubleTapIrq", uint64_t(d.gestureIrqs), 32);
        setProperty("ErhaiDoubleTapChecksumReject", uint64_t(d.checksumRejects), 32);
        setProperty("ErhaiDoubleTapWakeReq", uint64_t(d.wakeRequests), 32);
        setProperty("ErhaiDoubleTapWakeOk", uint64_t(d.wakeSuccesses), 32);
        setProperty("ErhaiDoubleTapWakeDedup", uint64_t(d.wakeDeduped), 32);
    }
}

void ErhaiTouchHID::publishSleepTraceProps() {
    if (__atomic_exchange_n(&s2idleDiagDirty, 0u, __ATOMIC_ACQ_REL)) {
        setProperty("ErhaiSleepTouchArmOk", uint64_t(s2idleArmOk), 32);
        setProperty("ErhaiSleepTouchArmFail", uint64_t(s2idleArmFail), 32);
        setProperty("ErhaiSleepTouchWakes", uint64_t(s2idleTouchWakes), 32);
        setProperty("ErhaiSleepTouchConfirmed", uint64_t(s2idleTouchConfirmed), 32);
        setProperty("ErhaiSleepTouchRejected", uint64_t(s2idleTouchRejected), 32);
        setProperty("ErhaiSleepTouchLastStatus", uint64_t(s2idleLastGestureStatus), 32);
        setProperty("ErhaiSleepTouchLastId", uint64_t(s2idleLastGestureId), 32);
        setProperty("ErhaiSleepTouchLastCode", uint64_t(s2idleLastGestureCode), 32);
    }
    if (!sleepTrace.needsPublish()) return;
    const auto &t = sleepTrace;
    setProperty("ErhaiSleepPreValid", uint64_t(t.preValid), 32);
    setProperty("ErhaiSleepPostValid", uint64_t(t.postValid), 32);
    setProperty("ErhaiSleepPhase", uint64_t(t.phase), 32);
    setProperty("ErhaiSleepCycle", uint64_t(t.cycle), 32);
    setProperty("ErhaiSleepOutcome", uint64_t(t.outcome), 32);
    setProperty("ErhaiSleepDisplayOffCount", uint64_t(t.displayOffCount), 32);
    setProperty("ErhaiSleepAckCount", uint64_t(t.ackCount), 32);
    setProperty("ErhaiSleepPoweredOnCount", uint64_t(t.poweredOnCount), 32);
    setProperty("ErhaiSleepWillNotSleepCount", uint64_t(t.willNotSleepCount), 32);
    setProperty("ErhaiSleepWillSleepMs", t.willSleepMs, 64);
    setProperty("ErhaiSleepAckDelayMs", uint64_t(t.ackDelayMs), 32);
    setProperty("ErhaiSleepDurationMs", uint64_t(t.durationMs), 32);
    setProperty("ErhaiSleepPreArmed", uint64_t(t.pre.armed), 32);
    setProperty("ErhaiSleepPreMode", uint64_t(t.pre.mode), 32);
    setProperty("ErhaiSleepPreDisarmed", uint64_t(t.preDisarmed), 32);
    setProperty("ErhaiSleepPreLidOpen", uint64_t(t.pre.lidOpen), 32);
    setProperty("ErhaiSleepPreIrqEnabled", uint64_t(t.pre.irqEnabled), 32);
    setProperty("ErhaiSleepPreIrqLatched", uint64_t(t.pre.irqLatched), 32);
    setProperty("ErhaiSleepPreGpioLevel", uint64_t(t.pre.gpioLevel), 32);
    setProperty("ErhaiSleepPreIrqCount", t.pre.irqCount, 64);
    setProperty("ErhaiSleepPreFwAlive", uint64_t(t.pre.fwAlive), 32);
    setProperty("ErhaiSleepPreResetState", uint64_t(t.pre.resetState), 32);
    setProperty("ErhaiSleepPreGestureAck", uint64_t(t.pre.gestureAck), 32);
    setProperty("ErhaiSleepPostLidOpen", uint64_t(t.post.lidOpen), 32);
    setProperty("ErhaiSleepPostIrqEnabled", uint64_t(t.post.irqEnabled), 32);
    setProperty("ErhaiSleepPostIrqLatched", uint64_t(t.post.irqLatched), 32);
    setProperty("ErhaiSleepPostGpioLevel", uint64_t(t.post.gpioLevel), 32);
    setProperty("ErhaiSleepPostIrqCount", t.post.irqCount, 64);
    setProperty("ErhaiSleepReloadResult", uint64_t(t.reloadResult), 32);
    setProperty("ErhaiSleepReloadAttempts", uint64_t(t.reloadAttempts), 32);
    setProperty("ErhaiSleepReloadMs", uint64_t(t.reloadMs), 32);
    sleepTrace.markPublished();
}

// Both execution paths serialize SPI transfers on their sole worker through TouchWakeMachine.
uint32_t ErhaiTouchHID::serviceStep() {
    if (screen.sync(this)) publishNativeProps();
    if (penRange.expire(nowMs())) releasePen();

    if (recoveryPending) wakeState.requestRecovery();
    WakeRequest req{};
    req.displayDark = __atomic_load_n(&displayDark, __ATOMIC_ACQUIRE) != 0;
    req.systemAsleep = __atomic_load_n(&systemAsleep, __ATOMIC_ACQUIRE) != 0;
    req.doubleTapEnabled = __atomic_load_n(&doubleTapEnabled, __ATOMIC_ACQUIRE) != 0;
    req.lidOpen = __atomic_load_n(&lidOpen, __ATOMIC_ACQUIRE) != 0;
    req.irqLive = irqPin.live();
    req.keepGestureInWillSleep = true;
    const bool wasArmed = wakeState.gestureArmed();

    if (__atomic_load_n(&sleepTracePending, __ATOMIC_ACQUIRE) || req.systemAsleep) {
        IOLockLock(screen.lock);
        req.systemAsleep = __atomic_load_n(&systemAsleep, __ATOMIC_ACQUIRE) != 0;
        sleepTrace.consumeInbox();
        __atomic_store_n(&sleepTracePending, 0u, __ATOMIC_RELEASE);
        IOLockUnlock(screen.lock);
    }
    if (!req.displayDark && !req.systemAsleep) armSampledThisDark = false;
    if (sleepTrace.needsPreSnapshot() && req.systemAsleep) {
        PreSleepSnapshot snap{};
        if (wasArmed) {
            snap.armed = softwareArmed ? PreArmedKind::SoftwareDoubleTap : PreArmedKind::HardwareGesture;
        }
        snap.mode = requestedMode();
        snap.lidOpen = req.lidOpen ? 1u : 0u;
        snap.irqEnabled = irqHwArmed() ? 1u : 0u;
        snap.irqLatched = (irqPin.ok && irqPin.latched()) ? 1u : 0u;
        snap.gpioLevel = interrupt.regs ? (interrupt.regs[1] & 1u) : 0u;
        snap.irqCount = edges + wakeState.doubleTap.gestureIrqs;
        if (armSampledThisDark) {
            snap.fwAlive = armFirmware ? PreFwAliveKind::Alive : PreFwAliveKind::Dead;
            snap.resetState = armReset;
            snap.gestureAck = softwareArmed ? 0xffu : uint32_t(wakeState.doubleTap.lastArmAck);
        }
        sleepTrace.recordPreSnapshot(snap);
        armSampledThisDark = false;
    }
    if (sleepTrace.needsPostSnapshot() && !req.systemAsleep) {
        PostWakeSnapshot snap{};
        snap.lidOpen = req.lidOpen ? 1u : 0u;
        snap.irqEnabled = irqHwArmed() ? 1u : 0u;
        snap.irqLatched = (irqPin.ok && irqPin.latched()) ? 1u : 0u;
        snap.gpioLevel = interrupt.regs ? (interrupt.regs[1] & 1u) : 0u;
        snap.irqCount = edges + wakeState.doubleTap.gestureIrqs;
        sleepTrace.recordPostSnapshot(snap);
    }

    struct Ops {
        ErhaiTouchHID *self;
        bool inSystemSleep;
        bool disarmedForSleep;
        void onSleep() {
            if (self->irqPin.ok) self->irqPin.mask();
            self->releasePen();
            self->cancelAllTouches();
            self->spi.stop();
            if (inSystemSleep) {
                const uint64_t parked = traceMs();
                if (self->ackPendingSleep()) self->sleepTrace.onAck(parked, disarmedForSleep);
            }
        }
        void prepareGesture() {
            self->releasePen();
            self->cancelAllTouches();
        }
        bool armGestureMode(uint8_t &ack) { return self->armGestureMode(ack); }
        void disarmGesture() {
            if (inSystemSleep) disarmedForSleep = true;
            self->hwGestureArmed = false;
            self->tap.clear();
            if (self->irqPin.ok) {
                self->irqPin.mask();
                self->irqPin.clear();
            }
        }
        GestureReadResult readGesture(uint8_t &id, uint8_t &code) { return self->readGestureFrame(id, code); }
        bool requestScreenWake() { return self->requestScreenWake(); }
        void syncPen() {
            uint32_t want = __atomic_load_n(&self->penWanted, __ATOMIC_ACQUIRE);
            const uint8_t applied = __atomic_load_n(&self->penApplied, __ATOMIC_RELAXED);
            if (!self->penKnown || want != applied) {
                if (!self->applyPenScan(uint8_t(want))) {
                    const uint32_t current = __atomic_load_n(&self->penApplied, __ATOMIC_RELAXED);
                    __atomic_compare_exchange_n(&self->penWanted, &want, current, false,
                                                __ATOMIC_RELEASE, __ATOMIC_RELAXED);
                }
            }
        }
        bool checkFirmwareAlive() {
            const bool alive = self->checkFirmwareAlive();
            if (alive) self->sleepTrace.onReloadSkippedAlive(traceMs());
            return alive;
        }
        bool reloadFirmware() {
            const bool allowDark = !inSystemSleep && self->requestedMode() != 0 &&
                                   __atomic_load_n(&self->lidOpen, __ATOMIC_ACQUIRE) != 0;
            const bool ok = self->reloadCascadeFirmware(allowDark);
            self->sleepTrace.onReloadResult(ok, traceMs());
            return ok;
        }
        bool irqLatched() { return self->irqPin.latched(); }
        void maskAndClearIrq() {
            self->irqPin.mask();
            self->irqPin.clear();
        }
        void armIrq() {
            if (self->irqPin.live()) self->irqPin.arm();
        }
        bool readFrame() {
            ++self->edges;
            return self->report();
        }
    } ops{this, req.systemAsleep, false};

    const uint32_t waitMs = wakeState.stepWithGesture(ops, req);
    if (req.systemAsleep) {
        const uint64_t parked = traceMs();
        if (ackPendingSleep()) sleepTrace.onAck(parked, ops.disarmedForSleep);
    }
    sleepTrace.onDisplayState(req.displayDark, req.systemAsleep);
    if (wasArmed != wakeState.gestureArmed()) {
        if (wakeState.gestureArmed() && interrupt.regs) {
            armConfig = interrupt.regs[2];
            armLevel = interrupt.regs[1] & 1u;
            armPending = irqPin.latched() ? 1u : 0u;
        }
        setProperty("TouchIrqArmed", irqHwArmed());
    }
    recoveryPending = wakeState.forceReload;
    const bool asleepNow = wakeState.asleep() || wakeState.gestureArmed();
    if (asleepNow != publishedAsleep || wakeState.wakes != publishedWakes ||
        wakeState.reloads != publishedReloads || wakeState.aliveSkips != publishedSkips) {
        publishedAsleep = asleepNow;
        publishedWakes = wakeState.wakes;
        publishedReloads = wakeState.reloads;
        publishedSkips = wakeState.aliveSkips;
        setProperty("TouchDisplayAsleep", asleepNow);
        setProperty("TouchWakeCount", uint64_t(wakeState.wakes), 32);
        setProperty("TouchWakeReloads", uint64_t(wakeState.reloads), 32);
        setProperty("TouchWakeAliveSkips", uint64_t(wakeState.aliveSkips), 32);
        setProperty("TouchIrqLive", irqPin.live());
        setProperty("TouchIrqArmed", irqHwArmed());
    }
    publishDoubleTapProps();
    if (!req.systemAsleep) publishSleepTraceProps();
    return penRange.waitMs(nowMs(), waitMs);
}

void ErhaiTouchHID::pollTick(OSObject *owner, IOTimerEventSource *timer) {
    auto *dev = static_cast<ErhaiTouchHID *>(owner);
    if (__atomic_load_n(&dev->stopping, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&dev->inPlatformSleep, __ATOMIC_ACQUIRE))
        return;
    __atomic_store_n(&dev->workerBusy, 1u, __ATOMIC_RELEASE);
    const uint32_t waitMs = __atomic_load_n(&dev->inPlatformSleep, __ATOMIC_ACQUIRE) ? kAsleepWaitMs : dev->serviceStep();
    __atomic_store_n(&dev->workerBusy, 0u, __ATOMIC_RELEASE);
    if (!__atomic_load_n(&dev->stopping, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&dev->inPlatformSleep, __ATOMIC_ACQUIRE) && !dev->shouldSleep()) {
        const uint32_t nextMs = dev->wakeState.forceReload ? waitMs : kDrainYieldMs;
        timer->setTimeoutMS(nextMs ? nextMs : kDrainYieldMs);
    }
}

void ErhaiTouchHID::waitWorker(volatile uint32_t *event, uint32_t seen, uint32_t waitMs) {
    const auto shouldWakeNow = [&]() {
        if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) ||
            sm8750irq::generation(event) != seen)
            return true;
        if (__atomic_load_n(&inPlatformSleep, __ATOMIC_ACQUIRE))
            return false;
        const bool irqExpected = !shouldSleep() || wakeState.gestureArmed();
        return screen.uuid.hasPending() ||
               (irqExpected && irqHwArmed() && irqPin.latched()) ||
               (injectEnabled && __atomic_load_n(&injectPending, __ATOMIC_ACQUIRE));
    };
    if (shouldWakeNow()) return;
    const uint32_t clampedMs = waitMs ? waitMs : 1u;
    // Sm8750Irq.h waitFor: 1/8 leeway on intervals >= 20 ms for kernel timer coalescing.
    const uint32_t leewayMs = clampedMs >= kFallbackPollMs ? clampedMs / 8u : 0u;
    uint64_t waitAbs = 0, leewayAbs = 0;
    nanoseconds_to_absolutetime(uint64_t(clampedMs) * 1000000ULL, &waitAbs);
    nanoseconds_to_absolutetime(uint64_t(leewayMs) * 1000000ULL, &leewayAbs);
    assert_wait_deadline_with_leeway(reinterpret_cast<event_t>(const_cast<uint32_t *>(event)), THREAD_UNINT,
                                     leewayMs ? TIMEOUT_URGENCY_SYS_NORMAL | TIMEOUT_URGENCY_LEEWAY
                                              : TIMEOUT_URGENCY_SYS_NORMAL,
                                     mach_absolute_time() + waitAbs, leewayAbs);
    if (shouldWakeNow()) {
        clear_wait(current_thread(), THREAD_AWAKENED);
        return;
    }
    thread_block(THREAD_CONTINUE_NULL);
}

// The shared primary handler masks GPIO162; this thread owns all SPI transfers.
void ErhaiTouchHID::irqThread(void *context, wait_result_t) {
    auto *dev = static_cast<ErhaiTouchHID *>(context);
    auto *event = &dev->irqPin.s->gen[dev->irqPin.slot];
    while (!__atomic_load_n(&dev->stopping, __ATOMIC_ACQUIRE)) {
        const uint32_t seen = sm8750irq::generation(event);
        uint32_t waitMs = kAsleepWaitMs;
        if (!__atomic_load_n(&dev->inPlatformSleep, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&dev->workerBusy, 1u, __ATOMIC_RELEASE);
            if (!__atomic_load_n(&dev->inPlatformSleep, __ATOMIC_ACQUIRE)) {
                waitMs = dev->serviceStep();
                if (dev->injectEnabled && !__atomic_load_n(&dev->inPlatformSleep, __ATOMIC_ACQUIRE) &&
                    __atomic_load_n(&dev->injectPending, __ATOMIC_ACQUIRE)) {
                    dev->playInject();
                    __atomic_store_n(&dev->workerBusy, 0u, __ATOMIC_RELEASE);
                    continue;
                }
            }
            __atomic_store_n(&dev->workerBusy, 0u, __ATOMIC_RELEASE);
        }
        dev->waitWorker(event, seen, waitMs);
    }
    dev->irqPin.mask();
    dev->ackPendingSleep();
    __atomic_store_n(&dev->running, 0u, __ATOMIC_RELEASE);
    thread_terminate(current_thread());
}

void ErhaiTouchHID::releaseBus() {
    unregisterTouchSysctls();
    __atomic_store_n(&stopping, 1u, __ATOMIC_RELEASE);
    displayFollow.stop();
    if (keyboardPublishNotifier) {
        keyboardPublishNotifier->remove();
        keyboardPublishNotifier = nullptr;
    }
    if (lidLock) {
        IOLockLock(lidLock);
        IONotifier *kbInt = keyboardInterestNotifier;
        keyboardInterestNotifier = nullptr;
        IOService *kb = keyboardService;
        keyboardService = nullptr;
        IOLockUnlock(lidLock);
        if (kbInt) kbInt->remove();
        OSSafeReleaseNULL(kb);
        IOLockFree(lidLock);
        lidLock = nullptr;
    }
    hallFollow.stop();
    if (sleepNotifier) {
        sleepNotifier->remove();
        sleepNotifier = nullptr;
    }
    if (pollAdded) {
        pollTimer->cancelTimeout();
        pollLoop->removeEventSource(pollTimer);
        pollAdded = false;
    }
    OSSafeReleaseNULL(pollTimer);
    OSSafeReleaseNULL(pollLoop);
    if (irqPin.ok) {
        sm8750irq::kick(&irqPin.s->gen[irqPin.slot]);
        while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) IOSleep(1);
        irqPin.mask();
        // The shared dispatcher retains its slot storage for the life of the kernel.
        __atomic_store_n(&irqPin.s->gpio1[irqPin.slot], 0u, __ATOMIC_RELEASE);
        __atomic_fetch_and(&irqPin.s->claimed, ~(1u << irqPin.slot), __ATOMIC_RELEASE);
        irqPin.ok = false;
    }
    ackPendingSleep();
    OSSafeReleaseNULL(firmware);
    cancelAllTouches();
    screen.close();
    if (injectLock) { IOLockFree(injectLock); injectLock = nullptr; }
    if (injectNext) { IOFreeData(injectNext, sizeof(InjectScript)); injectNext = nullptr; }
    if (injectPlay) { IOFreeData(injectPlay, sizeof(InjectScript)); injectPlay = nullptr; }
    if(pen){releasePen();pen->terminate(kIOServiceSynchronous);pen->release();pen=nullptr;}
    if (configured) {
        // INTR_CFG stays masked: an enabled pin without a slot would hold the line that the other drivers share.
        interrupt.regs[0]=interrupt.control;
        spi.stop();
        for (auto &pin : spi.pin) pin.restore();
        configured=false;
    }
    OSSafeReleaseNULL(interrupt.map);
    for (auto &pin : spi.pin) OSSafeReleaseNULL(pin.map);
}

bool ErhaiTouchHID::start(IOService *provider) {
    injectEnabled = bootArg("erhai-touch-inject", 0) != 0;
    spi.setRate(spiMaxHz);
    spi.owner = this;

    char why[160]{};
    bool irqOk=false;
    bool ready=interrupt.open(irq);
    for (unsigned i=0; ready && i<4; ++i) ready=spi.open(i,miso+i);
    if (ready) {
        configured=true;
        // Claim the GPIO mux as inputs, preload CS inactive first, then enable outputs.
        for (unsigned i=0; i<4; ++i) {
            spi.pin[i].configure(spi.drive(i),false);
            // GPIO48..51 carry SPI, never an interrupt in this driver.
            spi.pin[i].regs[2] = spi.pin[i].intr & ~0x81u;
        }
        __builtin_arm_dsb(0xf);
        spi.pin[TOUCH_SPI_CS].set(true); spi.pin[TOUCH_SPI_CLK].set(false); spi.pin[TOUCH_SPI_MOSI].set(false);
        spi.pin[TOUCH_SPI_CS].configure(spi.drive(TOUCH_SPI_CS),true);
        spi.pin[TOUCH_SPI_CLK].configure(spi.drive(TOUCH_SPI_CLK),true);
        spi.pin[TOUCH_SPI_MOSI].configure(spi.drive(TOUCH_SPI_MOSI),true);
        interrupt.configure(3,false);
        __builtin_arm_dsb(0xf);
        // This publishes the interrupt table that the keyboard, the charge pump and the pen charger match on. They must not go
        // without because the controller or its firmware file fails below.
        irqOk = irqPin.open("ErhaiTouch", irq, reinterpret_cast<uintptr_t>(interrupt.regs),
                            sm8750irq::tlmm::Trigger::falling, why, sizeof why, false);
        ready = hasDirection(interrupt, false);
        for (unsigned i=0; i<4; ++i) ready &= hasDirection(spi.pin[i], i!=0);
        if (!ready) IOLog("ErhaiTouch: GPIO mux/direction readback failed\n");
    }
    if (ready) {
        firmware = loadImage();
        if (!firmware) IOLog("ErhaiTouch: missing or invalid %s\n", firmwarePath);
        ready = firmware && download(static_cast<const uint8_t *>(firmware->getBytesNoCopy()));
    }
    if (!ready) { dumpPins(); releaseBus(); IOLog("ErhaiTouch: controller startup failed\n"); return false; }
    interrupt.regs[3]=0;
    nativeReset(screen.router);
    setProperty(PAT_PROPERTY, 0ULL, 32);
    setProperty("Built-In",true);
    if (!IOService::start(provider)) { releaseBus(); return false; }
    pen=OSTypeAlloc(ErhaiPenService);
    if(!pen || !pen->init()){OSSafeReleaseNULL(pen);releaseBus();IOService::stop(provider);return false;}
    if(!pen->attach(this)){OSSafeReleaseNULL(pen);releaseBus();IOService::stop(provider);return false;}
    if(!pen->start(this)){pen->detach(this);OSSafeReleaseNULL(pen);releaseBus();IOService::stop(provider);return false;}

    if (!screen.open(eventServicePublished, this)) { releaseBus(); IOService::stop(provider); return false; }

    if (injectEnabled) {
        injectLock = IOLockAlloc();
        injectNext = static_cast<InjectScript *>(IOMallocZeroData(sizeof(InjectScript)));
        injectPlay = static_cast<InjectScript *>(IOMallocZeroData(sizeof(InjectScript)));
        if (!injectLock || !injectNext || !injectPlay) {
            injectEnabled = false;
            IOLog("ErhaiTouch: dev injection allocation failed\n");
        }
    }

    lidLock = IOLockAlloc();
    setProperty("ErhaiDoubleTapMode", uint64_t(0), 32);
    setProperty("ErhaiDoubleTapWake", false);
    setProperty("ErhaiDoubleTapArmed", false);
    setProperty("ErhaiDoubleTapLidOpen", false);
    if (lidLock) {
        if (OSDictionary *kbMatch = IOService::nameMatching(SM8750_KEYBOARD_SERVICE)) {
            keyboardPublishNotifier = IOService::addMatchingNotification(
                gIOPublishNotification, kbMatch, &ErhaiTouchHID::keyboardPublished, this, nullptr);
            kbMatch->release();
        }
    }
    registerTouchSysctls(this, irqOk && injectEnabled);
    const bool watchingDisplay = displayFollow.start(&ErhaiTouchHID::displayPowerChanged, this, &ErhaiTouchHID::displayPublished);
    if (!watchingDisplay) {
        IOLog("ErhaiTouch: failed to watch NativeGopDisplay\n");
    }
    __atomic_store_n(&displayDark, displayFollow.dark() ? 1u : 0u, __ATOMIC_RELEASE);
    if (!hallFollow.start(&ErhaiTouchHID::sleepChanged, this)) IOLog("ErhaiTouch: failed to watch the keyboard cover\n");
    setName(SM8750_TOUCH_SERVICE);
    if (screen.sync(this)) publishNativeProps();
    if (!screen.device) {
        publishNativeProps();
        if (watchingDisplay) {
            IOLog("ErhaiTouch: waiting for NativeGopDisplay IOMFBUUID before publishing native touch screen\n");
        }
    }
    publishSleepTraceProps();
    // kQueueSleep runs ascending: ErhaiTouchHID (40000) before Sm8750Dpu (50000).
    // kQueueWake runs descending: ErhaiTouchHID (60000) before Sm8750Dpu (50000) resets panel.
    setProperty("IOPlatformSleepAction", 40000ULL, 32);
    setProperty("IOPlatformWakeAction", 60000ULL, 32);
    sleepNotifier = registerSleepWakeInterest(&ErhaiTouchHID::sleepWakeEntry, this);
    if (!irqOk) {
        IOLog("ErhaiTouch: IRQ setup failed: %s; falling back to 2 ms polling\n", why);
        // open() leaves the pin masked with raw-status latching enabled.
        pollLoop = IOWorkLoop::workLoop();
        pollTimer = IOTimerEventSource::timerEventSource(this, pollTick);
        pollAdded = pollLoop && pollTimer && pollLoop->addEventSource(pollTimer) == kIOReturnSuccess;
        if (!pollAdded) {
            IOLog("ErhaiTouch: polling worker setup failed\n");
            releaseBus(); IOService::stop(provider); return false;
        }
        pollTimer->setTimeoutMS(kDrainYieldMs);
        registerService();
        return true;
    }
    thread_t worker = nullptr;
    running = 1;
    if (kernel_thread_start(irqThread, this, &worker) != KERN_SUCCESS) {
        running = 0;
        releaseBus(); IOService::stop(provider); return false;
    }
    thread_deallocate(worker);
    registerService();
    return true;
}
void ErhaiTouchHID::stop(IOService *provider) {
    releaseBus();
    IOService::stop(provider);
}
