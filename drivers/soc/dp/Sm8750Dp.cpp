// SPDX-License-Identifier: BSD-2-Clause-Patent
// The SM8750 DisplayPort driver: the USB-C port's notifications, the client's wishes and the system's sleep in, DpOutput.h's sequences
// out on one thread. Boot argument sm8750-dp (Sm8750DpClient.h): at 0, or on a board without an external display, it publishes the
// port's state and writes no register.
// Copyright (c) 2026 hvp4cjj6yj
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <kern/thread.h>
#include <Sm8750AdspContract.h>
#include <Sm8750DpClient.h>
#include <Sm8750MmVotes.h>
#include <Sm8750PowerContract.h>
#include <Sm8750Usbss.h>
#include "CmdDb.h"
#include "DpBoard.h"
#include "DpOutput.h"
#include "Sm8750RpmhVote.h"

extern "C" {   // Sm8750Gpu
extern volatile uint32_t sm8750_mm_votes_owner;
extern volatile uint32_t sm8750_mm_votes[32];
}

namespace {

using namespace sm8750dp;

constexpr uint64_t kCmdDb = 0x81c60000;
constexpr uint32_t kCmdDbBytes = 0x20000;
constexpr uint32_t kMmTag = 0x44505458;     // "DPTX"
constexpr uint32_t kMmcxNeed = 0x140;       // NOM_L1, the display subsystem's own (DpuSlices.cpp kMmcxNeed)
constexpr IOReturn kSleepAckUs = 10000000;  // a link training cut short, and the way down

struct Window {
    uint64_t base;
    uint32_t bytes;
    uintptr_t va = 0;
};

// The two supplies of the QMP PHY, Linux's qcom,sm8750-qmp-usb3-dp-phy vdda-pll and vdda-phy.
struct Rail {
    const char *name;
    uint32_t mv, address = 0;
};

// DpOutput's Host.
struct DpHost {
    IOService *volatile dpu = nullptr;
    IOLock *lock = nullptr;
    volatile bool stale = false;   // what the thread works on changed: AUX and the waits end
    Sm8750DpClient client = {};
    void *context = nullptr;
    void (*withdrawn)(IOService *) = nullptr;
    IOService *owner = nullptr;
    // DpBlock's order.
    Window windows[5] = {{0x00100000, 0x51000}, {0x0f207000, 0x1000}, {0x0af00000, 0x9000}, {0x088e8000, 0x4000}, {0x0af54000, 0x3000}};
    Rail rails[2] = {{"ldog3", 1200}, {"ldod2", 880}};
    Sm8750MmArc mmcx = {};
    Sm8750MmVotes votes = {};
    bool prepared = false, railsOn = false;

    uint32_t rd(DpBlock block, uint32_t offset)
    {
        uint32_t v;
        __asm__ volatile("ldr %w0, [%1]\n dsb ld" : "=r"(v) : "r"(windows[unsigned(block)].va + offset) : "memory");
        return v;
    }
    void wr(DpBlock block, uint32_t offset, uint32_t v)
    {
        __asm__ volatile("str %w0, [%1]\n dsb sy" ::"r"(v), "r"(windows[unsigned(block)].va + offset) : "memory");
    }
    void delayUs(unsigned us) { us < 1000 ? IODelay(us) : IOSleep((us + 999) / 1000); }
    void sleepMs(unsigned ms) { IOSleep(ms); }
    bool wanted() { return !__atomic_load_n(&stale, __ATOMIC_ACQUIRE); }

    bool scanout(Sm8750DpuOutputOp op, const Sm8750DpuTiming *timing) { return request(op, timing) == kIOReturnSuccess; }
    bool hold()
    {
        IOReturn r;
        while ((r = request(kSm8750DpuOutputHold, nullptr)) == kIOReturnNotReady && wanted()) {}
        return r == kIOReturnSuccess;
    }
    IOReturn request(Sm8750DpuOutputOp op, const Sm8750DpuTiming *timing)
    {
        IOService *service = __atomic_load_n(&dpu, __ATOMIC_ACQUIRE);
        if (!service) return kIOReturnNoDevice;
        Sm8750DpuOutputRequest r = {};
        r.size = sizeof r;
        r.version = kSm8750DpuOutputVersion;
        r.op = op;
        if (timing) r.timing = *timing;
        return service->callPlatformFunction(kSm8750DpuOutputFunction, false, &r, nullptr, nullptr, nullptr);
    }
    bool sbu(bool dp, bool usb, uint8_t orientation) { return sm8750_usbss_set_dp(dp, usb, orientation) == 0; }
    bool power(bool on);
    bool prepare();
    void plugged(const Sm8750DpDisplay &display) { client.plugged(context, &display); }
    void unplugged()
    {
        client.unplugged(context);
        withdrawn(owner);
    }
};

const Sm8750MmVotesOps kMmOps = {
    nullptr,
    [](void *context, unsigned r) { return r == SM8750_MM_MMCX ? static_cast<DpHost *>(context)->mmcx.addr : 0; },
    [](void *context, unsigned r, uint32_t vlvl, uint32_t *hlvl) {
        return r == SM8750_MM_MMCX ? sm8750_mm_arc_level(&static_cast<DpHost *>(context)->mmcx, vlvl, hlvl) : -3;
    },
    [](void *, const Sm8750MmCmd *cmds, unsigned count) {
        sm8750_rpmh_cmd c[SM8750_MM_RESOURCES];
        for (unsigned i = 0; i < count; ++i) c[i] = {cmds[i].addr, cmds[i].data, 1};
        return sm8750_rpmh_write_batch(0, c, count) ? -5 : 0;
    },
    [](void *, uint32_t ms) { IOSleep(ms); },
    nullptr,
};

// Once: the register windows, and the RPMh addresses from AOP's command database.
bool DpHost::prepare()
{
    for (Window &w : windows) {
        IODeviceMemory *memory = IODeviceMemory::withRange(w.base, w.bytes);
        IOMemoryMap *map = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;   // kept
        OSSafeReleaseNULL(memory);
        if (!map) return false;
        w.va = uintptr_t(map->getVirtualAddress());
    }
    IODeviceMemory *memory = IODeviceMemory::withRange(kCmdDb, kCmdDbBytes);
    IOMemoryMap *map = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(memory);
    uint8_t *db = map ? static_cast<uint8_t *>(IOMallocData(kCmdDbBytes)) : nullptr;
    bool found = db;
    if (db) {
        const auto *words = reinterpret_cast<const volatile uint32_t *>(map->getVirtualAddress());
        for (uint32_t i = 0; i < kCmdDbBytes / 4; ++i) reinterpret_cast<uint32_t *>(db)[i] = words[i];
        for (Rail &r : rails) found &= sm8750_rpmh::cmdDbFind(db, kCmdDbBytes, r.name, &r.address) == 0;
        found &= sm8750_mm_cmd_db_arc(db, kCmdDbBytes, "mmcx.lvl", &mmcx) == 0;
        IOFreeData(db, kCmdDbBytes);
    }
    OSSafeReleaseNULL(map);
    votes = {.words = sm8750_mm_votes, .lock = &sm8750_mm_votes_owner, .tag = kMmTag, .client = SM8750_MM_DP};
    votes.floor[SM8750_MM_MMCX] = kMmcxNeed;
    static Sm8750MmVotesOps ops = kMmOps;
    ops.context = this;
    votes.ops = &ops;
    return found;
}

// MMCX, the controller's and DISPCC's domain, while the display runs; the PHY's two rails for good, USB's PHYs and others share them.
bool DpHost::power(bool on)
{
    if (on && !prepared && !(prepared = prepare())) return false;
    if (!prepared) return true;
    const uint32_t need[SM8750_MM_RESOURCES] = {0, on ? kMmcxNeed : 0, 0};
    if (sm8750_mm_votes_update(&votes, 1u << SM8750_MM_MMCX, need)) return false;
    for (const Rail &r : rails) {
        if (railsOn || !on) break;
        // qcom-rpmh-regulator.c: mode (7, high power), voltage, enable.
        const sm8750_rpmh_cmd c[] = {{r.address + 8, 7, 1}, {r.address, r.mv, 1}, {r.address + 4, 1, 1}};
        if (sm8750_rpmh_write_batch(0, c, 3)) return false;
    }
    railsOn |= on;
    return true;
}

const char *name(DpHotplugStatus status)
{
    switch (status) {
        case DpHotplugStatus::Disconnected: return "off";
        case DpHotplugStatus::Active: return "active";
        case DpHotplugStatus::InvalidPinLanes: return "no lanes";
        case DpHotplugStatus::EdidAuxError: return "EDID not read";
        case DpHotplugStatus::BadEdid: return "EDID not understood";
        case DpHotplugStatus::TrainFailed: return "link not trained";
        case DpHotplugStatus::NoMode: return "no mode fits";
        case DpHotplugStatus::StreamFailed: return "stream not started";
        case DpHotplugStatus::NoSink: return "adapter without a display";
        case DpHotplugStatus::UnsupportedTopology: return "several displays";
    }
    return "?";
}

}  // namespace

class Sm8750Dp : public IOService {
    OSDeclareDefaultStructors(Sm8750Dp)

public:
    bool start(IOService *provider) override;
    IOReturn setPowerState(unsigned long state, IOService *device) override;
    IOReturn callPlatformFunction(const OSSymbol *function, bool wait, void *p1, void *p2, void *p3, void *p4) override;

private:
    Sm8750DpMode mode;
    PortState ports[kPorts];
    DpHost host;
    DpOutput<DpHost> *output;
    // Under host.lock.
    DpDemand demand;
    bool work, asleep, sleepPending, clientFresh;

    static bool dpuPublished(void *self, void *, IOService *dpu, IONotifier *);
    static void event(void *context, const Sm8750PortEvent *raw);
    static void withdrawn(IOService *self);
    static void run(void *self, wait_result_t);
    void kick(bool stale);
    void publish();
};
OSDefineMetaClassAndStructors(Sm8750Dp, IOService)

// USB gates the PHY's clocks when the system sleeps: a power child of its driver has acknowledged its own way down before that.
static bool usbPublished(void *self, void *, IOService *usb, IONotifier *)
{
    usb->addPowerChild(static_cast<Sm8750Dp *>(self));
    return true;
}

bool Sm8750Dp::dpuPublished(void *context, void *, IOService *dpu, IONotifier *)
{
    auto *self = static_cast<Sm8750Dp *>(context);
    IOLockLock(self->host.lock);
    if (!self->host.dpu) {
        dpu->retain();
        __atomic_store_n(&self->host.dpu, dpu, __ATOMIC_RELEASE);
        self->kick(false);
    }
    IOLockUnlock(self->host.lock);
    return true;
}

// ErhaiPower's DSP thread: must not block.
void Sm8750Dp::event(void *context, const Sm8750PortEvent *raw)
{
    auto *self = static_cast<Sm8750Dp *>(context);
    const PortEvent e = decodePortEvent(raw->data, raw->length);
    if (!e.valid) return;
    PortState &state = self->ports[e.port];
    const PortStep step = portStep(state, e);
    self->setProperty("HPD", state.hpd ? kOSBooleanTrue : kOSBooleanFalse);
    self->setProperty("AltMode", state.dp ? kOSBooleanTrue : kOSBooleanFalse);
    self->setProperty("LaneCount", plugPlan(state).lanes, 32);
    self->setProperty("Orientation", state.orientation, 32);
    if (self->mode != kSm8750DpHotplug || e.port || (step.changes & kChRepeat)) return;
    IOLockLock(self->host.lock);
    self->demand.port = state;
    self->kick(step.changes & ~(kChIrqHpd | kChIrqLow));
    IOLockUnlock(self->host.lock);
}

// Under host.lock.
void Sm8750Dp::kick(bool stale)
{
    if (stale) __atomic_store_n(&host.stale, true, __ATOMIC_RELEASE);
    work = true;
    IOLockWakeup(host.lock, &work, true);
}

// The client's wishes went with its display.
void Sm8750Dp::withdrawn(IOService *service)
{
    auto *self = static_cast<Sm8750Dp *>(service);
    IOLockLock(self->host.lock);
    self->demand.on = true;
    self->demand.mode = {};
    IOLockUnlock(self->host.lock);
}

void Sm8750Dp::run(void *context, wait_result_t)
{
    auto *self = static_cast<Sm8750Dp *>(context);
    for (;;) {
        IOLockLock(self->host.lock);
        while (!self->work) IOLockSleep(self->host.lock, &self->work, THREAD_UNINT);
        self->work = false;
        __atomic_store_n(&self->host.stale, false, __ATOMIC_RELEASE);
        DpDemand demand = self->demand;
        demand.awake = self->host.client.plugged && !self->asleep;
        const bool fresh = self->clientFresh, sleeping = self->sleepPending;
        self->clientFresh = self->sleepPending = false;
        IOLockUnlock(self->host.lock);
        if (fresh) self->output->clientChanged();
        self->output->reconcile(demand);
        self->publish();
        if (sleeping) self->acknowledgeSetPowerState();
    }
}

void Sm8750Dp::publish()
{
    const DpHotplugStatus status = output->status();
    const bool active = status == DpHotplugStatus::Active;
    const DpLink link = output->link();
    const Sm8750DpDisplay &d = output->display();
    const char *failure = output->source().failure;
    char text[160];
    if (active) {
        const Sm8750DpuTiming &t = d.modes[d.current].timing;
        snprintf(text, sizeof text, "%s: %s %ux%u, %u kHz, %u lanes at %u Mbit/s", name(status), d.name, t.width, t.height, t.pixelKhz,
                 link.lanes, link.rateKhz / 100);
    } else {
        snprintf(text, sizeof text, "%s%s%s", name(status), failure ? ": " : "", failure ? failure : "");
    }
    OSObject *was = copyProperty("sm8750-dp");
    OSString *before = OSDynamicCast(OSString, was);
    if (!before || !before->isEqualTo(text)) IOLog("Sm8750Dp: %s\n", text);
    OSSafeReleaseNULL(was);
    setProperty("sm8750-dp", text);
    setProperty("sm8750-dp-aux", output->source().auxTransfers, 32);
    setProperty("sm8750-dp-aux-errors", output->source().auxErrors, 32);
}

// Sm8750PowerContract.h: every vote and clock is given back before the system sleeps.
IOReturn Sm8750Dp::setPowerState(unsigned long state, IOService *)
{
    if (!output) return sm8750power::kAckNow;
    IOLockLock(host.lock);
    const bool sleep = state == sm8750power::kOff;
    const bool changed = sleep != asleep;
    asleep = sleep;
    sleepPending = sleep && changed;
    if (changed) kick(true);
    IOLockUnlock(host.lock);
    return sleep && changed ? kSleepAckUs : sm8750power::kAckNow;
}

IOReturn Sm8750Dp::callPlatformFunction(const OSSymbol *function, bool wait, void *p1, void *p2, void *p3, void *p4)
{
    if (!function || !function->isEqualTo(kSm8750DpDisplayFunction)) return IOService::callPlatformFunction(function, wait, p1, p2, p3, p4);
    const auto *r = static_cast<const Sm8750DpDisplayRequest *>(p1);
    if (!r || r->size != sizeof *r || r->version != kSm8750DpDisplayVersion) return kIOReturnBadArgument;
    if (!output) return kIOReturnUnsupported;
    IOReturn result = kIOReturnSuccess;
    IOLockLock(host.lock);
    switch (r->op) {
        case kSm8750DpAttach:
            host.client = *r->client;
            host.context = r->context;
            clientFresh = true;
            break;
        case kSm8750DpSelect: demand.mode = r->timing; break;
        case kSm8750DpPower: demand.on = r->on; break;
        default: result = kIOReturnBadArgument;
    }
    if (result == kIOReturnSuccess) kick(false);
    IOLockUnlock(host.lock);
    return result;
}

bool Sm8750Dp::start(IOService *provider)
{
    if (!IOService::start(provider)) return false;
    mode = kExternalDisplay ? sm8750DpMode() : kSm8750DpOff;
    if (mode != kSm8750DpOff) {
        host.lock = IOLockAlloc();
        host.owner = this;
        host.withdrawn = withdrawn;
        if (!host.lock) return false;
        output = IONewZero(DpOutput<DpHost>, 1);
        if (!output) return false;
        new (output) DpOutput<DpHost>(host);
        if (mode == kSm8750DpTest1440p60) output->test = &kTest1440p60;
        if (mode == kSm8750DpTest2160p60) output->test = &kTest2160p60;
    }
    static const Sm8750PortClient client = {event};
    if (sm8750_port_events(&client, this) < 0) return false;
    retain();   // the port's events have no end, nor has the thread
    if (output) {
        thread_t thread;
        if (kernel_thread_start(run, this, &thread) != KERN_SUCCESS) return false;
        thread_set_thread_name(thread, "Sm8750Dp");
        thread_deallocate(thread);
        sm8750power::join(this);
        OSDictionary *usb = serviceMatching("Sm8750Dwc3"), *dpu = serviceMatching("Sm8750Dpu");
        addMatchingNotification(gIOPublishNotification, usb, usbPublished, this);
        addMatchingNotification(gIOPublishNotification, dpu, dpuPublished, this);
        OSSafeReleaseNULL(usb);
        OSSafeReleaseNULL(dpu);
    }
    registerService();
    return true;
}
