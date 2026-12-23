/* SPDX-License-Identifier: MIT */
#include "GpuUserClient.h"
#include "Adreno830Status.h"
#include "NativeAdrenoPciIdentity.h"
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSData.h>
#include <string.h>
#include <sys/kernel_types.h>

extern "C" {
void proc_name(int pid,char *,int);
int proc_selfpid(void);
proc_t current_proc(void);
int csproc_get_platform_binary(proc_t);
const char *cs_identity_get(proc_t);
uid_t kauth_getuid(void);
}
/* IOSurface.kext's exported members, called with the object first. */
OSObject *surfaceLookUp(OSObject *root,uint32_t id,task_t) __asm("__ZN13IOSurfaceRoot13lookupSurfaceEjP4task");
IOMemoryDescriptor *surfaceMemory(const OSObject *) __asm("__ZNK9IOSurface19getMemoryDescriptorEv");
uint64_t surfaceOffset(const OSObject *) __asm("__ZNK9IOSurface14getAllocOffsetEv");
uint64_t surfaceBytes(const OSObject *) __asm("__ZNK9IOSurface12getAllocSizeEv");
/* A surface's current device cache is the one whose device wrote it last. A CPU lock of the surface makes it nobody's and calls the cache's
 * control function (IOSurface::synchronize_device_caches). */
class IOSurfaceDeviceCache;
class IOSurfaceSharedEvent;
using DeviceCacheControl=void (*)(void *accelerator,IOSurfaceDeviceCache *,unsigned operation,unsigned long long,unsigned long long);
static_assert(__builtin_ptrauth_type_discriminator(DeviceCacheControl)==0xf8d7,"IOSurfaceDeviceCache::wait authenticates the pointer with it");
enum : unsigned {CacheWait=2,CacheRelease=3,CacheSignal=9};   /* wait(), accelRelease(), signalEventOperation() */
struct CacheSignalRequest {uint64_t operation,value;IOSurfaceSharedEvent *event;IOReturn result;};
IOSurfaceDeviceCache *cacheCreate(OSObject *surface,void *accelerator,unsigned buffer,unsigned plane,void *list)
    __asm("__ZN20IOSurfaceDeviceCache30withSurfaceBufferOnAcceleratorEP9IOSurfacePvjjP24IOSurfaceDeviceCacheList");
void cacheSetControl(IOSurfaceDeviceCache *,void *context,DeviceCacheControl) __asm("__ZN20IOSurfaceDeviceCache14setControlFuncEPvPFvS0_PS_jyyE");
int cacheSetCurrent(IOSurfaceDeviceCache *) __asm("__ZN20IOSurfaceDeviceCache10setCurrentEv");
void cacheMemoryValid(IOSurfaceDeviceCache *,bool flush) __asm("__ZN20IOSurfaceDeviceCache20processorDataUpdatedEb");
void eventSignal(IOSurfaceSharedEvent *,uint64_t value) __asm("__ZN20IOSurfaceSharedEvent15signalCompletedEy");

namespace {
GpuDevice *gDevice;
IOService *gService;
GpuLegacy gLegacy;
IOService *gSurfaceRoot;

bool callerIsRenderServer()
{
    proc_t process=current_proc();
    const char *id=process && csproc_get_platform_binary(process)?cs_identity_get(process):nullptr;
    return id && !strcmp(id,"com.apple.WindowServer");
}

bool findSurface(void *task,uint32_t id,void **surface,IOMemoryDescriptor **memory,uint64_t *offset,uint64_t *bytes)
{
    IOService *root=__atomic_load_n(&gSurfaceRoot,__ATOMIC_ACQUIRE);
    if(!root) {
        OSDictionary *match=IOService::nameMatching("IOSurfaceRoot");
        root=match?IOService::copyMatchingService(match):nullptr;
        if(match)match->release();
        if(!root || !root->metaCast("IOSurfaceRoot")) {OSSafeReleaseNULL(root);return false;}
        IOService *none=nullptr;
        if(!__atomic_compare_exchange_n(&gSurfaceRoot,&none,root,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {root->release();root=none;}
    }
    OSObject *found=surfaceLookUp(root,id,static_cast<task_t>(task));
    if(!found)return false;
    *memory=surfaceMemory(found);*offset=surfaceOffset(found);*bytes=surfaceBytes(found);
    if(!*memory || !*bytes) {found->release();return false;}
    *surface=found;
    return true;
}
void controlCache(void *,IOSurfaceDeviceCache *cache,unsigned operation,unsigned long long argument,unsigned long long)
{
    GpuRun run{};
    if(operation==CacheWait)gDevice->waitSurface(cache,UINT64_MAX,&run);
    else if(operation==CacheRelease)reinterpret_cast<OSObject *>(cache)->release();
    else if(operation==CacheSignal) {
        auto *signal=reinterpret_cast<CacheSignalRequest *>(argument);
        signal->result=gDevice->waitSurface(cache,UINT64_MAX,&run);
        if(!signal->result)eventSignal(signal->event,signal->value);
    }
}
void *watchSurface(void *surface)
{
    IOSurfaceDeviceCache *cache=cacheCreate(static_cast<OSObject *>(surface),gService,1,0,nullptr);   /* buffer 0 is the CPU's */
    if(cache)cacheSetControl(cache,gDevice,controlCache);
    return cache;
}
void surfaceWritten(void *watch)
{
    auto *cache=static_cast<IOSurfaceDeviceCache *>(watch);
    cacheSetCurrent(cache);
    cacheMemoryValid(cache,false);                     /* the GPU writes the surface's own pages: purging them loses the picture */
}
void surfaceDone(void *surface,void *watch)
{
    if(watch)static_cast<OSObject *>(watch)->release();
    static_cast<OSObject *>(surface)->release();
}
IOMemoryMap *mapIn(IOMemoryDescriptor *memory,void *task,bool cached,uint64_t *address)
{
    IOMemoryMap *map=memory->createMappingInTask(static_cast<task_t>(task),0,kIOMapAnywhere|(cached?0:kIOMapWriteCombineCache));
    if(map)*address=map->getAddress();
    return map;
}
void unmap(IOMemoryMap *map) {map->release();}
void pageDone(void *page) {static_cast<IOBufferMemoryDescriptor *>(page)->release();}
}

/* An event on its way to another task: what the send right names. */
class GpuEventPort final : public OSObject {
    OSDeclareFinalStructors(GpuEventPort)
public:
    GpuTimeline *timeline=nullptr;                     /* counted */
    /* Takes the caller's reference. */
    static GpuEventPort *with(GpuTimeline *event)
    {
        auto *port=new GpuEventPort;
        if(!port || !port->init()) {event->release();OSSafeReleaseNULL(port);return nullptr;}
        port->timeline=event;
        return port;
    }
    void free() APPLE_KEXT_OVERRIDE {if(timeline)timeline->release();OSObject::free();}
};
OSDefineMetaClassAndFinalStructors(GpuEventPort,OSObject)

/* The sandbox profiles of the system's programs let them open a class of this name. */
class AGXDeviceUserClient final : public IOUserClient {
    OSDeclareFinalStructors(AGXDeviceUserClient)
    task_t task_=nullptr;
    GpuConnection *connection_=nullptr;
    IOMemoryMap *page_=nullptr;
    GpuLegacy::Client legacy_{};
    uint32_t type_=0;
    uint32_t closed_=0;
    IOReturn call(uint32_t method,const void *in,uint32_t in_bytes,void *out,uint32_t out_bytes);
public:
    IOReturn mount(task_t,uint32_t type);
    void close();
    IOReturn clientClose() APPLE_KEXT_OVERRIDE;
    void free() APPLE_KEXT_OVERRIDE;
    IOReturn clientMemoryForType(UInt32 type,IOOptionBits *options,IOMemoryDescriptor **memory) APPLE_KEXT_OVERRIDE;
    IOReturn externalMethod(uint32_t selector,IOExternalMethodArguments *,IOExternalMethodDispatch *,OSObject *,void *) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndFinalStructors(AGXDeviceUserClient,IOUserClient)

IOReturn AGXDeviceUserClient::mount(task_t task,uint32_t type)
{
    task_=task;type_=type;
    legacy_={nullptr,task,type==GpuLegacyHoldOpenType && (kauth_getuid()==0 || kauth_getuid()==88)};   /* 88: _windowserver */
    if(type==GpuLegacyHoldOpenType)return kIOReturnSuccess;
    if(gDevice->lost())return kIOReturnNotResponding;
    auto *page=IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,kIODirectionInOut,GpuPageBytes,GpuPageSize);
    if(!page)return kIOReturnNoMemory;
    memset(page->getBytesNoCopy(),0,GpuPageBytes);
    char name[32]={};
    proc_name(proc_selfpid(),name,sizeof name);        /* for the log lines */
    connection_=gDevice->open(static_cast<GpuPage *>(page->getBytesNoCopy()),page,proc_selfpid(),name,callerIsRenderServer());
    if(!connection_) {page->release();return kIOReturnNoMemory;}
    if(type==GpuOpenType)return (page_=page->createMappingInTask(task,0,kIOMapAnywhere|kIOMapReadOnly))?kIOReturnSuccess:kIOReturnNoMemory;
    legacy_.connection=connection_;
    return gLegacy.open(&legacy_);
}
void AGXDeviceUserClient::close()
{
    if(__atomic_exchange_n(&closed_,1,__ATOMIC_ACQ_REL))return;
    if(type_!=GpuOpenType)gLegacy.close(&legacy_);
    if(connection_)gDevice->close(connection_);
}
IOReturn AGXDeviceUserClient::clientClose()
{
    close();
    terminate();
    return kIOReturnSuccess;
}
void AGXDeviceUserClient::free()
{
    if(connection_)gDevice->forget(connection_);
    OSSafeReleaseNULL(page_);
    IOUserClient::free();
}
IOReturn AGXDeviceUserClient::clientMemoryForType(UInt32 type,IOOptionBits *options,IOMemoryDescriptor **memory)
{
    if(type_!=GpuLegacyOpenType || !(*memory=gLegacy.copyMemory(&legacy_,type)))return kIOReturnUnsupported;
    *options=kIOMapAnywhere|kIOMapWriteCombineCache;
    return kIOReturnSuccess;
}
IOReturn AGXDeviceUserClient::externalMethod(uint32_t selector,IOExternalMethodArguments *a,IOExternalMethodDispatch *,OSObject *,void *)
{
    if(!a || a->scalarInputCount || a->scalarOutputCount || a->structureInputDescriptor || a->structureOutputDescriptor)
        return kIOReturnBadArgument;
    if(type_!=GpuOpenType)
        return gLegacy.call(&legacy_,selector,a->structureInput,a->structureInputSize,a->structureOutput,a->structureOutputSize);
    return call(selector,a->structureInput,a->structureInputSize,a->structureOutput,a->structureOutputSize);
}
IOReturn AGXDeviceUserClient::call(uint32_t method,const void *in,uint32_t in_bytes,void *out,uint32_t out_bytes)
{
    enum : uint16_t {Arrays=UINT16_MAX};               /* a header and its arrays, which the device measures */
    static const struct {uint16_t in,out;} sizes[GpuMethodCount]={
        {0,sizeof(GpuInfo)},{sizeof(GpuBoCreate),sizeof(GpuBoCreated)},{sizeof(GpuBoState),sizeof(GpuBoState)},{0,sizeof(GpuQueueCreated)},
        {sizeof(GpuEventCreate),sizeof(GpuEventCreated)},{sizeof(GpuHandle),sizeof(GpuPort)},{sizeof(GpuPoint),0},
        {Arrays,sizeof(GpuSubmitted)},{Arrays,0},{sizeof(GpuHandle),0}};
    if(method>=GpuMethodCount)return kIOReturnUnsupported;
    if((sizes[method].in!=Arrays && in_bytes!=sizes[method].in) || out_bytes!=sizes[method].out)return kIOReturnBadArgument;
    const auto request=[in]<class T>(T *v) {memcpy(v,in,sizeof *v);};
    const auto reply=[out](const auto &v) {memcpy(out,&v,sizeof v);return kIOReturnSuccess;};
    IOReturn status;
    switch(method) {
    case GpuMethodInfo: {
        GpuInfo info;
        gDevice->info(&info);
        info.page=page_->getAddress();
        return reply(info);
    }
    case GpuMethodBoCreate: {
        GpuBoCreate create;
        GpuBoCreated created;
        request(&create);
        status=gDevice->createBo(connection_,task_,create,&created);
        return status?status:reply(created);
    }
    case GpuMethodBoState: {
        GpuBoState state;
        request(&state);
        status=gDevice->setBoState(connection_,state,&state.state);
        return status?status:reply(state);
    }
    case GpuMethodQueueCreate: {
        GpuQueueCreated created;
        status=gDevice->createQueue(connection_,&created);
        return status?status:reply(created);
    }
    case GpuMethodEventCreate: {
        GpuEventCreate create;
        GpuEventCreated created;
        request(&create);
        if(create.zero || (create.port && create.initial))return kIOReturnBadArgument;
        OSObject *named=nullptr;
        if(create.port && copyObjectForPortNameInTask(task_,create.port,&named)!=kIOReturnSuccess)return kIOReturnBadArgument;
        auto *port=OSDynamicCast(GpuEventPort,named);
        status=create.port && !port?kIOReturnBadArgument:gDevice->createEvent(connection_,port?port->timeline:nullptr,create.initial,&created);
        OSSafeReleaseNULL(named);
        return status?status:reply(created);
    }
    case GpuMethodEventExport: {
        GpuHandle event;
        request(&event);
        GpuTimeline *timeline=gDevice->copyEvent(connection_,event.handle);
        if(!timeline)return kIOReturnBadArgument;
        auto *port=GpuEventPort::with(timeline);
        if(!port)return kIOReturnNoMemory;
        GpuPort name{};
        status=copyPortNameForObjectInTask(task_,port,&name.name);
        port->release();
        return status?status:reply(name);
    }
    case GpuMethodEventSignal: {
        GpuPoint point;
        request(&point);
        return gDevice->signal(connection_,point);
    }
    case GpuMethodSubmit: {
        GpuSubmitted submitted;
        status=gDevice->submit(connection_,in,in_bytes,&submitted.value);
        return status?status:reply(submitted);
    }
    case GpuMethodWait: return gDevice->wait(connection_,in,in_bytes);
    default: {
        GpuHandle object;
        request(&object);
        return gDevice->closeHandle(connection_,object.handle);
    }
    }
}

IOReturn GpuNewUserClient(IOService *provider,task_t task,void *security,uint32_t type,OSDictionary *properties,IOUserClient **handler)
{
    *handler=nullptr;
    if(!gDevice)return kIOReturnNotReady;
    if(type!=GpuOpenType && type!=GpuLegacyOpenType && type!=GpuLegacyHoldOpenType)return kIOReturnUnsupported;
    auto *client=new AGXDeviceUserClient;
    if(!client)return kIOReturnNoMemory;
    IOReturn status=client->initWithTask(task,security,type,properties)?client->mount(task,type):kIOReturnNoResources;
    if(!status && !client->attach(provider))status=kIOReturnNoResources;
    if(!status && !client->start(provider)) {client->detach(provider);status=kIOReturnNoResources;}
    if(status) {
        client->close();
        client->release();
        return status;
    }
    *handler=client;
    return kIOReturnSuccess;
}

/* What the accelerator (AGXAccelerator, the board's) matches on. */
class NativeAdrenoGpuPublished final : public IOService {
    OSDeclareFinalStructors(NativeAdrenoGpuPublished)
public:
    IOReturn newUserClient(task_t task,void *security,UInt32 type,OSDictionary *properties,IOUserClient **handler) APPLE_KEXT_OVERRIDE
    {return GpuNewUserClient(this,task,security,type,properties,handler);}
};
OSDefineMetaClassAndFinalStructors(NativeAdrenoGpuPublished,IOService)

static void setBytes(const char *key,const void *bytes,unsigned count)
{
    if(OSData *data=OSData::withBytes(bytes,count)) {gService->setProperty(key,data);data->release();}
}
IOReturn GpuPublish(GpuDevice *device,GpuDeviceConfig config)
{
    config.services.surface=findSurface;config.services.surface_watch=watchSurface;config.services.surface_written=surfaceWritten;
    config.services.surface_done=surfaceDone;
    config.services.map=mapIn;config.services.unmap=unmap;config.services.page_done=pageDone;
    IOReturn status=device->start(config);
    if(!status)status=gLegacy.start(device);
    if(status)return status;
    auto *service=new NativeAdrenoGpuPublished;
    if(!service || !service->init() || !service->attach(IOService::getPlatform())) {OSSafeReleaseNULL(service);return kIOReturnNoMemory;}
    service->setName("NativeAdrenoGpu");
    gService=service;
    const NativeAdrenoPciBytes vendor=NativeAdrenoPciLe32(NativeAdrenoPciVendorQualcomm),chip=NativeAdrenoPciLe32(config.info.chip_id);
    setBytes(NativeAdrenoPciVendorKey,vendor.b,sizeof vendor.b);
    setBytes(NativeAdrenoPciDeviceKey,chip.b,sizeof chip.b);
    __atomic_store_n(&gDevice,device,__ATOMIC_RELEASE);
    service->registerService();
    return kIOReturnSuccess;
}
GpuDevice *GpuPublished() {return __atomic_load_n(&gDevice,__ATOMIC_ACQUIRE);}
GpuLegacy &GpuLegacyInterface() {return gLegacy;}
extern "C" void adreno830_board_status(const Adreno830Status *status) {if(GpuPublished())setBytes("Adreno830Status",status,sizeof *status);}
