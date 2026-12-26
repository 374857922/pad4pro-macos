// SPDX-License-Identifier: BSD-2-Clause-Patent
// Functions that write the commands of an indirect command buffer: shader::Commands says what they are.
#include "../nir_commands.h"
#include "builtins.h"

namespace compiler {
namespace {

using shader::Commands, shader::CommandGrid, shader::DrawCommand, shader::DispatchCommand, shader::KernelPipeline, shader::RenderPipeline;

struct Place {
    nir_builder *b;
    nir_def *commands, *command;                       // addresses

    explicit Place(const Call &c, unsigned at = 0) : b(c.b()), commands(c.def(at)) {
        nir_def *offset = nir_imul(b, nir_u2u32(b, c.def(at + 1)), header(offsetof(Commands, stride)));
        command = nir_iadd(b, commands, nir_u2u64(b, nir_iadd_imm(b, offset, sizeof(Commands))));
    }
    nir_def *header(uint32_t offset) const {
        return nir_load_global(b, 1, 32, nir_iadd_imm(b, commands, offset), .access = gl_access_qualifier(ACCESS_NON_WRITEABLE | ACCESS_CAN_REORDER), .align_mul = 4);
    }
    nir_def *part(uint32_t offset) const { return nir_iadd_imm(b, command, offset); }
    nir_def *element(nir_def *first, nir_def *index, uint32_t stride) const {
        return nir_iadd(b, command, nir_u2u64(b, nir_iadd(b, first, nir_imul_imm(b, index, stride))));
    }
    void store(nir_def *address, std::initializer_list<nir_def *> words) const { shader::storeWords(b, address, words); }
    void fill(nir_def *address, uint32_t word, uint32_t count) const {
        shader::storeWords(b, address, std::vector<nir_def *>(count, nir_imm_int(b, word)));
    }
    nir_def *partAt(uint32_t offset) const { return nir_iadd(b, command, nir_u2u64(b, header(offset))); }      // which the header has at OFFSET
    void writeDraw(std::span<nir_def *const> words) const { shader::storeWords(b, partAt(offsetof(Commands, draw)), words); }
    nir_def *hasPipeline() const { return nir_ine(b, header(offsetof(Commands, work)), header(offsetof(Commands, strides))); }
};

nir_def *word(const Call &c, unsigned i) { return nir_u2u32(c.b(), c.def(i)); }

}  // namespace

// ---- draws

// (commands, index)
Value resetDraw(const Call &c) {
    const Place at(c);
    nir_def *words[DrawCommand::words];
    std::ranges::fill(words, nir_imm_int(at.b, shader::nothing));
    at.writeDraw(words);
    c.t.when(at.hasPipeline(), [&] { at.fill(at.partAt(offsetof(Commands, work)), RenderPipeline::none, 1); });
    nir_def *strides = at.header(offsetof(Commands, strides)), *size = nir_isub(at.b, at.header(offsetof(Commands, draw)), strides);
    c.t.repeat(nir_ushr_imm(at.b, size, 2), [&](nir_def *n) { at.fill(at.element(strides, n, 4), shader::nothing, 1); });
    return {};
}

// (commands, index, pipeline)
Value setDrawPipeline(const Call &c) {
    const Place at(c);
    c.t.when(at.hasPipeline(), [&] {
        nir_def *to = at.partAt(offsetof(Commands, work));
        for (uint32_t offset = 0; offset < sizeof(RenderPipeline::bind); offset += 16) {
            nir_def *words = nir_load_global(at.b, 4, 32, nir_iadd_imm(at.b, c.def(2), offset), .align_mul = 16);
            nir_store_global(at.b, words, nir_iadd_imm(at.b, to, offset), .align_mul = 4);
        }
    });
    return {};
}

// (commands, index, address, stride, buffer index). The stride is for a pipeline that leaves it open.
Value setCommandVertexBuffer(const Call &c) {
    const Place at(c);
    auto *b = c.b();
    nir_def *index = word(c, 4), *address = c.def(2), *known = nir_ult(b, index, at.header(offsetof(Commands, vertexBuffers)));
    nir_def *strides = at.header(offsetof(Commands, strides)), *setsStrides = nir_ine(b, strides, at.header(offsetof(Commands, draw)));
    c.t.when(known, [&] {
        nir_def *size = nir_bcsel(b, nir_ieq_imm(b, address, 0), nir_imm_int(b, 0), nir_imm_int(b, -1));
        nir_def *words = nir_vec3(b, nir_unpack_64_2x32_split_x(b, address), nir_unpack_64_2x32_split_y(b, address), size);
        nir_store_global(b, words, at.element(nir_imm_int(b, DrawCommand::vertexTable), index, shader::bufferTableStride), .align_mul = 8);
    });
    c.t.when(nir_iand(b, known, setsStrides), [&] {
        nir_def *given = nir_ine_imm(b, c.def(3), DrawCommand::pipelineStride), *none = nir_imm_int(b, shader::nothing);
        nir_def *at4 = nir_iadd_imm(b, nir_ishl_imm(b, index, 2), DrawCommand::strideRegister(0));
        nir_def *parity = nir_ishl_imm(b, nir_iand_imm(b, nir_bit_count(b, at4), 1), 27);
        nir_def *packet = nir_ixor(b, nir_ior(b, nir_ishl_imm(b, at4, 8), parity), nir_imm_int(b, shader::registerPacket(0, 1)));
        at.store(at.element(strides, index, 8), {nir_bcsel(b, given, packet, none), nir_bcsel(b, given, word(c, 3), none)});
    });
    return {};
}

// STRIDE is null for a table that has none.
static Value setTableBuffer(const Call &c, unsigned number, uint32_t tableOffset, uint32_t countOffset, nir_def *stride) {
    const Place at(c);
    auto *b = c.b();
    nir_def *index = word(c, number), *table = at.header(tableOffset), *known = nir_ult(b, index, at.header(countOffset));
    c.t.when(known, [&] {
        nir_def *words = nir_unpack_64_2x32(b, c.def(2));
        if (stride) words = nir_vec3(b, nir_channel(b, words, 0), nir_channel(b, words, 1), stride);
        nir_store_global(b, words, at.element(table, index, shader::bufferTableStride), .align_mul = 8);
    });
    return {};
}
// (commands, index, address, buffer index)
Value setCommandFragmentBuffer(const Call &c) {
    return setTableBuffer(c, 3, offsetof(Commands, fragmentTable), offsetof(Commands, fragmentBuffers), nullptr);
}

// (commands, index, type, first vertex, count, instances, base instance)
Value drawFromCommand(const Call &c) {
    Place(c).writeDraw(shader::drawWords(c.b(), word(c, 2), word(c, 4), nullptr, 0, word(c, 5), word(c, 3), word(c, 6)));
    return {};
}
// (commands, index, type, count, indices, instances, base vertex, base instance)
Value drawIndexedFromCommand(const Call &c) {
    Place(c).writeDraw(shader::drawWords(c.b(), word(c, 2), word(c, 3), c.def(4), c.name.ends_with("i16") ? 16 : 32, word(c, 5), word(c, 6), word(c, 7)));
    return {};
}

// ---- dispatches

namespace {

constexpr uint32_t gridPart(uint32_t offset) { return offsetof(DispatchCommand, grid) + offset; }
constexpr uint32_t lengthsPart = gridPart(sizeof(CommandGrid));

nir_def *load(const Place &at, uint32_t offset) { return nir_load_global(at.b, 1, 32, at.part(offset), .align_mul = 4); }

// The register for the threadgroup memory, which the pipeline and what is bound decide together, in any order.
void writeMemory(const Place &at, nir_def *pipeline, nir_def *bound) {
    auto *b = at.b;
    nir_def *bytes = nir_iadd(b, nir_ishl_imm(b, nir_ushr_imm(b, pipeline, KernelPipeline::declaredShift), 4), bound);
    nir_def *kilobytes = nir_ushr_imm(b, nir_iadd_imm(b, bytes, 1023), 10);
    nir_def *value = nir_ior(b, nir_iand_imm(b, pipeline, KernelPipeline::registerMask), nir_iadd_imm(b, nir_umax_imm(b, kilobytes, 2), -1));
    nir_def *known = nir_ine_imm(b, pipeline, 0), *none = nir_imm_int(b, shader::nothing);
    nir_def *packet = nir_bcsel(b, known, nir_imm_int(b, DispatchCommand::memoryPacket), none);
    at.store(at.part(offsetof(DispatchCommand, memory)), {packet, nir_bcsel(b, known, value, none)});
}

}  // namespace

// (commands, index)
Value resetDispatch(const Call &c) {
    const Place at(c);
    constexpr uint32_t packets = offsetof(DispatchCommand, barrier);
    at.fill(at.part(packets), shader::nothing, (offsetof(DispatchCommand, rest) - packets) / 4);
    at.fill(at.part(gridPart(0)), 0, sizeof(CommandGrid) / 4);
    c.t.repeat(at.header(offsetof(Commands, threadgroupBuffers)), [&](nir_def *n) {
        nir_store_global(at.b, nir_imm_int(at.b, 0), at.element(nir_imm_int(at.b, lengthsPart), n, 4), .align_mul = 4);
    });
    return {};
}

// (commands, index, pipeline)
Value setCommandPipeline(const Call &c) {
    const Place at(c);
    auto *b = c.b();
    nir_def *words = nir_load_global(b, 4, 32, c.def(2), .align_mul = 16);
    nir_def *memory = nir_load_global(b, 1, 32, nir_iadd_imm(b, c.def(2), offsetof(KernelPipeline, memory)), .align_mul = 4);
    nir_store_global(b, words, at.part(offsetof(DispatchCommand, pipeline)), .align_mul = 4);
    nir_store_global(b, memory, at.part(gridPart(offsetof(CommandGrid, pipeline))), .align_mul = 4);
    writeMemory(at, memory, load(at, gridPart(offsetof(CommandGrid, bound))));
    return {};
}

// (commands, index, address, stride, buffer index)
Value setCommandKernelBuffer(const Call &c) {
    return setTableBuffer(c, 4, offsetof(Commands, kernelTable), offsetof(Commands, kernelBuffers), word(c, 3));
}

// (commands, index, length, buffer index)
Value setCommandThreadgroupMemory(const Call &c) {
    const Place at(c);
    auto *b = c.b();
    auto rounded = [&](nir_def *length) { return nir_iand_imm(b, nir_iadd_imm(b, length, 15), ~15u); };
    nir_def *index = word(c, 3), *length = word(c, 2);
    c.t.when(nir_ult(b, index, at.header(offsetof(Commands, threadgroupBuffers))), [&] {
        nir_def *place = at.element(nir_imm_int(b, lengthsPart), index, 4);
        nir_def *less = rounded(nir_load_global(b, 1, 32, place, .align_mul = 4));
        nir_def *bound = nir_iadd(b, nir_isub(b, load(at, gridPart(offsetof(CommandGrid, bound))), less), rounded(length));
        nir_store_global(b, length, place, .align_mul = 4);
        nir_store_global(b, bound, at.part(gridPart(offsetof(CommandGrid, bound))), .align_mul = 4);
        writeMemory(at, load(at, gridPart(offsetof(CommandGrid, pipeline))), bound);
    });
    return {};
}

// (commands, index, origin, size)
Value setCommandRegion(const Call &c) {
    const Place at(c);
    nir_store_global(at.b, c.def(2), at.part(gridPart(offsetof(CommandGrid, region.origin))), .align_mul = 4);
    nir_store_global(at.b, c.def(3), at.part(gridPart(offsetof(CommandGrid, region.size))), .align_mul = 4);
    return {};
}

// (commands, index)
Value setCommandBarrier(const Call &c) {
    const Place at(c);
    const auto &waits = DispatchCommand::waits;
    at.store(at.part(offsetof(DispatchCommand, barrier)), {nir_imm_int(at.b, waits[0]), nir_imm_int(at.b, waits[1]), nir_imm_int(at.b, waits[2])});
    return {};
}
Value clearCommandBarrier(const Call &c) {
    const Place at(c);
    at.fill(at.part(offsetof(DispatchCommand, barrier)), shader::nothing, std::size(DispatchCommand::waits));
    return {};
}

// (commands, index, threadgroups, threads per threadgroup)
Value dispatchThreadgroupsFromCommand(const Call &c) {
    shader::writeDispatch(c.b(), Place(c).command, nir_imul(c.b(), c.def(2), c.def(3)), c.def(3));
    return {};
}
// (commands, index, threads, threads per threadgroup)
Value dispatchThreadsFromCommand(const Call &c) {
    shader::writeDispatch(c.b(), Place(c).command, c.def(2), c.def(3));
    return {};
}

// (commands)
Value commandCount(const Call &c) {
    nir_def *count = nir_load_global(c.b(), 1, 32, nir_iadd_imm(c.b(), c.def(0), offsetof(Commands, count)), .align_mul = 4);
    return {c.t.fit(count, c.call.getType())};
}

}  // namespace compiler
