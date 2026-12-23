// SPDX-License-Identifier: BSD-2-Clause-Patent
// The kernel owns memory: Close gives it back once the jobs submitted so far are done, so nothing is kept or retired here.
#include "tu_knl_darwin.h"

#include <algorithm>
#include <vector>

#include "tu_cs.h"
#include "tu_device.h"
#include "tu_knl.h"

// gem_handle has 32 bits, the kernel's handles 64.
uint64_t tu_darwin_handle(const struct tu_bo *bo) { return bo->unique_id; }

static kern_return_t create(struct tu_device *dev, struct vk_object_base *base, const GpuBoCreate &request, struct tu_bo **out) {
    GpuBoCreated made;
    if (kern_return_t failed = kernel::call(GpuMethodBoCreate, request, &made))
        return failed;
    auto *bo = static_cast<struct tu_bo *>(vk_zalloc(&dev->vk.alloc, sizeof(struct tu_bo), 8, VK_SYSTEM_ALLOCATION_SCOPE_DEVICE));
    if (!bo) {
        kernel::call(GpuMethodClose, GpuHandle{made.handle});
        return KERN_RESOURCE_SHORTAGE;
    }
    bo->size = made.bytes;
    bo->iova = made.iova;
    bo->map = reinterpret_cast<void *>(made.cpu);
    bo->never_unmap = true;
    bo->refcnt = 1;
    bo->base = base;
    bo->unique_id = made.handle;
    *out = bo;
    return KERN_SUCCESS;
}

static VkResult create(struct tu_device *dev, struct vk_object_base *base, const GpuBoCreate &request, const char *name, struct tu_bo **out) {
    const kern_return_t failed = create(dev, base, request, out);
    return failed ? vk_errorf(dev, VK_ERROR_OUT_OF_DEVICE_MEMORY, "%s: %" PRIu64 " bytes refused: %#x", name, request.bytes, failed) : VK_SUCCESS;
}

kern_return_t tu_darwin_import(struct tu_device *dev, GpuBoSource source, uint64_t object, uint64_t bytes, struct tu_bo **out) {
    return create(dev, nullptr, {.object = object, .bytes = bytes, .source = source}, out);
}

// Memoryless memory is an address until a pass renders to it outside tile memory; then the same object gets pages.
static VkResult back(struct tu_device *dev, const struct tu_bo *address, struct tu_bo **out) {
    GpuBoState state = {.handle = tu_darwin_handle(address), .state = GpuBoKeep};
    if (kernel::call(GpuMethodBoState, state, &state))
        return vk_error(dev, VK_ERROR_OUT_OF_DEVICE_MEMORY);
    auto *bo = static_cast<struct tu_bo *>(vk_alloc(&dev->vk.alloc, sizeof(struct tu_bo), 8, VK_SYSTEM_ALLOCATION_SCOPE_DEVICE));
    if (!bo)
        return vk_error(dev, VK_ERROR_OUT_OF_HOST_MEMORY);
    *bo = *address;
    bo->lazy = true;
    *out = bo;
    return VK_SUCCESS;
}

static VkResult bo_init(struct tu_device *dev, struct vk_object_base *base, struct tu_bo **out, uint64_t size, uint64_t, uint64_t,
                        VkMemoryPropertyFlags property, enum tu_bo_alloc_flags flags, struct tu_sparse_vma *lazy, const char *name) {
    if (lazy)
        return back(dev, lazy->kgsl.virtual_bo, out);
    uint32_t wanted = 0;
    if (!(property & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
        wanted |= GpuBoNoCpu;
    if (property & VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
        wanted |= GpuBoCached;
    if (flags & TU_BO_ALLOC_GPU_READ_ONLY)
        wanted |= GpuBoGpuReadOnly;
    return create(dev, base, {.bytes = size, .source = GpuBoNew, .flags = wanted}, name, out);
}

static VkResult bo_map(struct tu_device *dev, struct tu_bo *bo, void *) {
    return bo->map ? VK_SUCCESS : vk_error(dev, VK_ERROR_MEMORY_MAP_FAILED);
}

static void bo_finish(struct tu_device *dev, struct tu_bo *bo) {
    if (!p_atomic_dec_zero(&bo->refcnt))
        return;
    if (!bo->lazy)
        kernel::call(GpuMethodClose, GpuHandle{tu_darwin_handle(bo)});
    vk_free(&dev->vk.alloc, bo);
}

static VkResult sparse_vma_init(struct tu_device *dev, struct vk_object_base *base, struct tu_sparse_vma *vma, uint64_t *iova,
                                enum tu_sparse_vma_flags, uint64_t size, uint64_t, uint64_t) {
    VkResult result = create(dev, base, {.bytes = size, .source = GpuBoNew, .flags = GpuBoNoCpu | GpuBoUnbacked}, "memoryless",
                             &vma->kgsl.virtual_bo);
    if (result == VK_SUCCESS)
        *iova = vma->kgsl.virtual_bo->iova;
    return result;
}

static void sparse_vma_finish(struct tu_device *dev, struct tu_sparse_vma *vma) { bo_finish(dev, vma->kgsl.virtual_bo); }

// ---- submission

struct Streams {
    struct Group { size_t start; const uint32_t *words; };
    std::vector<GpuIb> ibs;
    std::vector<Group> groups;                         // of a command buffer, or of Turnip's own
};

static void *submit_create(struct tu_device *) { return new Streams; }
static void submit_finish(struct tu_device *, void *streams) { delete static_cast<Streams *>(streams); }

static void submit_add_entries(struct tu_device *, void *submit, struct tu_cs_entry *entries, unsigned count) {
    auto *streams = static_cast<Streams *>(submit);
    if (count)
        streams->groups.push_back({streams->ibs.size(), reinterpret_cast<uint32_t *>(static_cast<char *>(entries->bo->map) + entries->offset)});
    for (unsigned i = 0; i < count; i++)
        streams->ibs.push_back({.iova = entries[i].bo->iova + entries[i].offset, .dwords = entries[i].size / 4});
}

// Where the job that begins with stream FIRST ends. A command buffer begins by naming its thread and concurrent binning state; a job that
// began anywhere else would run on the binning processor with nothing set up for it, and the GPU would hang.
static size_t end_of_job(const Streams &streams, size_t first, size_t room) {
    if (streams.ibs.size() - first <= room)
        return streams.ibs.size();
    size_t end = first;
    for (const Streams::Group &group : streams.groups)
        if (group.start > first && group.start <= first + room && *group.words == pm4_pkt7_hdr(CP_THREAD_CONTROL, 1))
            end = group.start;
    return end;
}

static void submit_add_bind(struct tu_device *, void *, struct tu_sparse_vma *, uint64_t, struct tu_bo *, uint64_t, uint64_t) {
    UNREACHABLE("no sparse binding: has_sparse is false");
}

template <class T>
static char *append(char *to, std::span<const T> items) {
    return std::copy_n(reinterpret_cast<const char *>(items.data()), items.size_bytes(), to);
}

static VkResult queue_submit(struct tu_queue *tu, void *submit, struct vk_sync_wait *, uint32_t, struct vk_sync_signal *, uint32_t,
                             struct tu_u_trace_submission_data *) {
    auto *queue = container_of(tu, struct tu_darwin_queue, tu);
    const auto *streams = static_cast<Streams *>(submit);
    const std::span<const GpuIb> ibs = streams->ibs;

    alignas(GpuSubmit) char message[GpuMaxInput];
    static_assert(sizeof(GpuIb) == sizeof(GpuSurfaceUse) && sizeof(GpuIb) == sizeof(GpuPoint));
    const size_t room = (sizeof(message) - sizeof(GpuSubmit)) / sizeof(GpuIb);
    const size_t named = queue->surfaces.size() + queue->waits.size() + queue->signals.size();

    size_t first = 0;
    do {
        const size_t end = named < room ? end_of_job(*streams, first, room - named) : first;
        const bool last = end == ibs.size();
        if (named > room || (end == first && !last))
            return vk_errorf(tu->device, VK_ERROR_UNKNOWN, "%zu streams with %zu surfaces and events are more than a job holds",
                             ibs.size() - first, named);
        const std::span<const GpuPoint> waits = first == 0 ? queue->waits : std::span<const GpuPoint>();
        const std::span<const GpuPoint> signals = last ? queue->signals : std::span<const GpuPoint>();
        *reinterpret_cast<GpuSubmit *>(message) = {
            .queue = queue->kernel.handle, .ibs = uint16_t(end - first), .surfaces = uint16_t(queue->surfaces.size()),
            .waits = uint16_t(waits.size()), .signals = uint16_t(signals.size()),
        };
        char *at = append(message + sizeof(GpuSubmit), ibs.subspan(first, end - first));
        at = append(append(append(at, queue->surfaces), waits), signals);
        GpuSubmitted done;
        if (kern_return_t failed = kernel::call(GpuMethodSubmit, message, at - message, &done, sizeof(done)))
            return vk_errorf(tu->device, VK_ERROR_DEVICE_LOST, "submission refused: %#x", failed);
        queue->value = done.value;
        first = end;
    } while (first < ibs.size());
    return VK_SUCCESS;
}

// ---- device

static VkResult device_init(struct tu_device *dev) {
    dev->fd = -1;
    return VK_SUCCESS;
}

static VkResult device_check_status(struct tu_device *dev) {
    return kernel::lost() ? vk_device_set_lost(&dev->vk, "the GPU is lost") : VK_SUCCESS;
}

static const struct tu_knl darwin = {
    .name = "darwin",
    .device_init = device_init,
    .device_finish = [](struct tu_device *) {},
    .device_check_status = device_check_status,
    .submitqueue_new = [](struct tu_device *, struct tu_queue *) { return 0; },
    .submitqueue_close = [](struct tu_device *, struct tu_queue *) {},
    .bo_init = bo_init,
    .bo_map = bo_map,
    .bo_allow_dump = [](struct tu_device *, struct tu_bo *) {},
    .bo_finish = bo_finish,
    .submit_create = submit_create,
    .submit_finish = submit_finish,
    .submit_add_entries = submit_add_entries,
    .submit_add_bind = submit_add_bind,
    .queue_submit = queue_submit,
    .sparse_vma_init = sparse_vma_init,
    .sparse_vma_finish = sparse_vma_finish,
};

VkResult tu_knl_darwin_load(struct tu_instance *instance) {
    const GpuInfo &info = kernel::info();
    auto *device = static_cast<struct tu_physical_device *>(
        vk_zalloc(&instance->vk.alloc, sizeof(struct tu_physical_device), 8, VK_SYSTEM_ALLOCATION_SCOPE_INSTANCE));
    if (!device)
        return vk_error(instance, VK_ERROR_OUT_OF_HOST_MEMORY);

    device->instance = instance;
    device->local_fd = device->master_fd = device->kgsl_dma_fd = -1;
    device->dev_id.chip_id = info.chip_id;
    device->gmem_size = info.gmem_bytes;
    device->gmem_base = info.gmem_base;
    device->uche_trap_base = info.uche_trap_base;
    device->ubwc_config.highest_bank_bit = info.highest_bank_bit;
    device->ubwc_config.bank_swizzle_levels = info.ubwc_swizzle;
    device->ubwc_config.macrotile_mode = info.macrotile_mode ? FDL_MACROTILE_8_CHANNEL : FDL_MACROTILE_4_CHANNEL;
    device->has_lazy_bos = true;
    device->has_cached_coherent_memory = info.flags & GpuInfoCached;
    device->submitqueue_priority_count = 1;
    device->heap = {.size = INT64_MAX, .flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};   // the kernel keeps the budget
    instance->drirc.misc.expose_device_local_only_memory_type = true;
    instance->knl = &darwin;

    VkResult result = tu_physical_device_init(device, instance);
    if (result != VK_SUCCESS) {
        vk_free(&instance->vk.alloc, device);
        return result;
    }
    list_addtail(&device->vk.link, &instance->vk.physical_devices.list);
    return VK_SUCCESS;
}
