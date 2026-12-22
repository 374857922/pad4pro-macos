// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "device.h"
#include "util/hash_table.h"

namespace adreno {

// Every kind of slot comes in twos, as a texture needs. The first two stay empty: a descriptor of zeroes reads as an unbound texture.
constexpr uint32_t slotsEach = 2, firstCapacity = 1024;

size_t SamplerHash::operator()(const shader::SamplerState &state) const {
    static_assert(std::is_trivially_copyable_v<shader::SamplerState> && sizeof(shader::SamplerState) == 24, "hashed as bytes");
    return _mesa_hash_data(&state, sizeof(state));
}

uint64_t heapAddress(Device *d) { return state(d).heap.address.load(std::memory_order_acquire); }

static void *descriptor(Heap &heap, uint32_t slot) {
    return static_cast<char *>(heap.memory.contents) + size_t(slot) * shader::heapSlotBytes;
}

static bool grow(Device *d) {
    Heap &heap = state(d).heap;
    const uint32_t capacity = heap.capacity ? 2 * heap.capacity : firstCapacity;
    Allocation bigger;
    if (!allocate(d, VkDeviceSize(capacity) * shader::heapSlotBytes, shader::heapSlotBytes, Storage::Shared, &bigger))
        return false;
    const Allocation old = heap.memory;
    if (heap.capacity)
        memcpy(bigger.contents, old.contents, size_t(heap.touched) * shader::heapSlotBytes);
    heap.memory = bigger;
    heap.capacity = capacity;
    {
        // A job names the heap it was bound to until submit moves it to the present one, so the old one goes between two submissions.
        std::lock_guard lock(state(d).submitting);
        heap.address.store(bigger.address, std::memory_order_release);
    }
    if (old.memory)
        free(d, old);
    return true;
}

bool makeHeap(Device *d) {
    state(d).heap.touched = slotsEach;
    return grow(d);
}

static uint32_t reserve(Device *d) {
    Heap &heap = state(d).heap;
    while (!heap.freed.empty() && state(d).jobs.done(heap.freed.front().first)) {
        heap.free.push_back(heap.freed.front().second);
        heap.freed.pop_front();
    }
    if (!heap.free.empty()) {
        const uint32_t slot = heap.free.back();
        heap.free.pop_back();
        return slot;
    }
    if (heap.touched == heap.capacity && !grow(d))
        return 0;
    const uint32_t slot = heap.touched;
    heap.touched += slotsEach;
    return slot;
}

uint32_t reserveTexture(Device *d) {
    std::lock_guard lock(state(d).heap.mutex);
    return reserve(d);
}

static bool writeSampler(Device *d, const shader::SamplerState &s, void *to) {
    const VkSamplerReductionModeCreateInfo reduction = {.sType = VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO,
                                                        .reductionMode = VkSamplerReductionMode(s.reduction)};
    const VkSamplerCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .pNext = &reduction,
        .magFilter = VkFilter(s.magFilter),
        .minFilter = VkFilter(s.minFilter),
        .mipmapMode = VkSamplerMipmapMode(s.mipmapMode),
        .addressModeU = VkSamplerAddressMode(s.addressU),
        .addressModeV = VkSamplerAddressMode(s.addressV),
        .addressModeW = VkSamplerAddressMode(s.addressW),
        .mipLodBias = s.lodBias,
        .anisotropyEnable = s.maxAnisotropy > 1,
        .maxAnisotropy = float(s.maxAnisotropy),
        .compareEnable = s.compareOp != VK_COMPARE_OP_NEVER,
        .compareOp = VkCompareOp(s.compareOp),
        // Vulkan's own recipe for one level: a level of detail above zero still has to choose minFilter.
        .minLod = s.mipmapped ? s.lodMin : 0,
        .maxLod = s.mipmapped ? s.lodMax : 0.25f,
        .borderColor = VkBorderColor(s.borderColor),
        .unnormalizedCoordinates = s.unnormalized,
    };
    VkSampler sampler;
    if (vkCreateSampler(d->handle, &info, nullptr, &sampler) != VK_SUCCESS)
        return false;
    const VkDescriptorGetInfoEXT get = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT, .type = VK_DESCRIPTOR_TYPE_SAMPLER,
                                        .data = {.pSampler = &sampler}};
    vkGetDescriptorEXT(d->handle, &get, shader::heapSlotBytes, to);
    vkDestroySampler(d->handle, sampler, nullptr);
    return true;
}

uint32_t reserveSampler(Device *d, const shader::SamplerState &wanted) {
    Heap &heap = state(d).heap;
    std::lock_guard lock(heap.mutex);
    if (auto found = heap.samplers.find(wanted); found != heap.samplers.end()) {
        found->second.uses++;
        return found->second.slot;
    }
    const uint32_t slot = reserve(d);
    if (!slot)
        return 0;
    if (!writeSampler(d, wanted, descriptor(heap, slot))) {
        heap.free.push_back(slot);
        return 0;
    }
    heap.samplers[wanted] = {.slot = slot, .uses = 1};
    heap.samplerAt[slot] = wanted;
    return slot;
}

void releaseSlot(Device *d, uint32_t slot) {
    Heap &heap = state(d).heap;
    std::lock_guard lock(heap.mutex);
    if (auto sampler = heap.samplerAt.find(slot); sampler != heap.samplerAt.end()) {
        auto shared = heap.samplers.find(sampler->second);
        if (--shared->second.uses)
            return;
        heap.samplers.erase(shared);
        heap.samplerAt.erase(sampler);
    }
    heap.freed.push_back({state(d).jobs.newest(), slot});
}

static void write(Device *d, uint32_t slot, VkDescriptorType type, const VkDescriptorDataEXT &data) {
    const VkDescriptorGetInfoEXT get = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT, .type = type, .data = data};
    vkGetDescriptorEXT(d->handle, &get, shader::heapSlotBytes, descriptor(state(d).heap, slot));
}

void writeTexture(Device *d, uint32_t slot, VkImageView sampled, VkImageView writable) {
    const VkDescriptorImageInfo read = {.imageView = sampled}, written = {.imageView = writable};
    std::lock_guard lock(state(d).heap.mutex);
    write(d, slot, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, {.pSampledImage = &read});
    write(d, shader::writableSlot(slot), VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {.pStorageImage = &written});
}

void writeTexelBuffer(Device *d, uint32_t slot, uint64_t address, VkDeviceSize bytes, VkFormat format) {
    const VkDescriptorAddressInfoEXT texels = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_ADDRESS_INFO_EXT, .address = address, .range = bytes,
                                               .format = format};
    std::lock_guard lock(state(d).heap.mutex);
    write(d, slot, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, {.pUniformTexelBuffer = &texels});
    write(d, shader::writableSlot(slot), VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, {.pStorageTexelBuffer = &texels});
}

}  // namespace adreno
