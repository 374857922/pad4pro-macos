// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "device.h"
#include "tu_cmd_buffer.h"
#include "tu_pipeline.h"
#include "tu_shader.h"
#include "util/blob.h"

namespace adreno {

template <chip CHIP>
static size_t tessellationBytes() { return TU_TESS<CHIP>::BO_SIZE; }

// Turnip makes the tessellation buffer when a pipeline first needs it, with no way to say that it could not.
static bool makeTessellationBuffer(tu_device *tu) {
    mtx_lock(&tu->mutex);
    const bool made = tu->tess_bo || tu_bo_init_new(tu, nullptr, &tu->tess_bo, TU_CALLX(tu, tessellationBytes)(),
                                                    TU_BO_ALLOC_INTERNAL_RESOURCE, "tess") == VK_SUCCESS;
    mtx_unlock(&tu->mutex);
    return made;
}

ShaderCode *loadShader(Device *d, std::span<const uint8_t> code) {
    tu_device *tu = state(d).tu;
    blob_reader blob;
    blob_reader_init(&blob, code.data(), code.size());
    tu_shader *shader = tu_shader_read(tu, nullptr, 0, &blob);
    if (!shader)
        return nullptr;
    auto *loaded = reinterpret_cast<ShaderCode *>(shader);
    if (blob.overrun || blob.current != blob.end || (shader->variant->type == MESA_SHADER_TESS_CTRL && !makeTessellationBuffer(tu))) {
        freeShader(d, loaded);
        return nullptr;
    }
    return loaded;
}

void freeShader(Device *d, ShaderCode *code) { vk_pipeline_cache_object_unref(&state(d).tu->vk, &reinterpret_cast<tu_shader *>(code)->base); }

ShaderLink link(ShaderCode *code) {
    static_assert(sizeof(ShaderLink) == sizeof(tu_pipeline_shader_stage_shader_create_info) &&
                  offsetof(ShaderLink, shader) == offsetof(tu_pipeline_shader_stage_shader_create_info, shader));
    return {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_SHADER_CREATE_INFO_TU, nullptr, code};
}

// ---- pipelines that commands choose, see shader::KernelPipeline

// What tu_dispatch sets for a shader besides its state. The tiles in which the hardware starts threadgroups suit those of eight rows.
template <chip CHIP> static void emitForAnyDispatch(tu_cs *cs, const ir3_shader_variant *v, uint32_t threadgroupBytes) {
    const uint16_t size[] = {8, 8, 1};
    const bool alongZ = ir3_cs_z_column_order(v, size, nullptr);
    // A GPU without double waves has the wave's size in the pipeline's state, and this always says double.
    const bool twice = v->info.double_threadsize || !cs->device->physical_device->info->props.supports_double_threadsize;
    tu_cs_emit_regs(cs, SP_CS_WGE_CNTL(CHIP, .linearlocalidregid = regid(63, 0), .threadsize = twice ? THREAD128 : THREAD64,
                                       .workgrouprastorderzfirsten = alongZ, .wgtilewidth = 4,
                                       .wgtileheight = ir3_cs_wg_tile_height(size[1], alongZ)));
    if (v->instrlen > cs->device->physical_device->info->props.instr_cache_size) {
        tu_emit_raw_event_write<CHIP>(nullptr, cs, DEBUG_LABEL, false);     // this must not reach the dispatch before
        tu_cs_emit_regs(cs, A6XX_SP_PS_INSTR_SIZE(v->instrlen));
        tu_emit_raw_event_write<CHIP>(nullptr, cs, DEBUG_LABEL, false);
    }
    with_crb (cs, 2) tu6_emit_cs_shared_size<CHIP>(crb, cs->device, v, threadgroupBytes);
}

bool makeKernelPipeline(Device *d, VkPipeline pipeline, uint32_t declaredBytes, bool bound, std::span<const uint32_t> record, Allocation *memory) {
    using shader::KernelPipeline;
    const tu_shader *shader = tu_pipeline_from_handle(pipeline)->shaders[MESA_SHADER_COMPUTE];
    constexpr uint32_t more = 16;                      // words of emitForAnyDispatch and for the record's address
    const uint32_t recordWords = align(record.size(), 4), words = shader->state.size + more;
    if (!allocate(d, sizeof(KernelPipeline) + 4 * (recordWords + words), 64, Storage::Shared, memory)) return false;

    auto *const made = static_cast<KernelPipeline *>(memory->contents);
    auto *const contents = reinterpret_cast<uint32_t *>(made + 1);
    std::ranges::copy(record, contents);
    const uint64_t recordAddress = memory->address + sizeof *made, packets = recordAddress + 4 * recordWords;
    tu_cs cs;
    tu_cs_init_external(&cs, state(d).tu, contents + recordWords, contents + recordWords + words, packets, false);
    tu_cs_begin(&cs);
    tu_cs_reserve_space(&cs, words);
    // A copy: these packets run at the last level, where no buffer can call another.
    const auto *code = static_cast<const uint32_t *>(tu_suballoc_bo_map(const_cast<tu_suballoc_bo *>(&shader->bo)));
    tu_cs_emit_array(&cs, code + (shader->state.iova - shader->bo.iova) / 4, shader->state.size);
    tu_cs_emit(&cs, shader::registerPacket(shader::SP_SHARED_CONSTANT_GFX, 2));
    tu_cs_emit_qw(&cs, recordAddress);
    // A command that inherits the pipeline cannot tell how much memory it needs, so that has all there is.
    TU_CALLX(state(d).tu, emitForAnyDispatch)(&cs, shader->variant, bound ? shader::mostThreadgroupBytes : declaredBytes);
    const uint32_t length = cs.cur - cs.start, memoryRegister = cs.cur[-1];
    tu_cs_end(&cs);
    *made = {.jump = {shader::packet(CP_INDIRECT_BUFFER, 3), uint32_t(packets), uint32_t(packets >> 32), length},
             .memory = KernelPipeline::memoryOf(memoryRegister, declaredBytes)};
    return true;
}

}  // namespace adreno
