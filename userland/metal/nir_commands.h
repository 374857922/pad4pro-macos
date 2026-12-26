// SPDX-License-Identifier: BSD-2-Clause-Patent
// How shaders write commands into memory, see shader::Commands: the ones the compiler makes of a client's functions, and the backend's own.
#pragma once
#include "compiler/nir/nir_builder.h"
#include "shader_abi.h"

#include <algorithm>
#include <array>
#include <span>

namespace shader {

inline void storeWords(nir_builder *b, nir_def *address, std::span<nir_def *const> words) {
    for (size_t i = 0; i < words.size(); i += 4)
        nir_store_global(b, nir_vec(b, const_cast<nir_def **>(&words[i]), unsigned(std::min<size_t>(words.size() - i, 4))), nir_iadd_imm(b, address, 4 * i), .align_mul = 4);
}

// A DrawCommand's work, for a MTLPrimitiveType. Without INDICES the draw has none, else theirs are INDEXBITS wide.
inline std::array<nir_def *, DrawCommand::words> drawWords(nir_builder *b, nir_def *type, nir_def *count, nir_def *indices, unsigned indexBits,
                                                           nir_def *instances, nir_def *baseVertex, nir_def *baseInstance) {
    std::array<nir_def *, DrawCommand::words> words;
    for (unsigned i = 0; i < DrawCommand::words; ++i) words[i] = nir_imm_int(b, DrawCommand::packets[i]);
    words[DrawCommand::BaseVertex] = words[DrawCommand::VertexAdded] = baseVertex;
    words[DrawCommand::BaseInstance] = words[DrawCommand::InstanceAdded] = baseInstance;
    words[DrawCommand::Instances] = instances;
    words[DrawCommand::Count] = count;
    nir_def *initiator = nir_iand_imm(b, nir_ushr(b, nir_imm_int(b, DrawCommand::primitives), nir_imul_imm(b, type, 4)), 15);
    if (indices) {
        nir_def *restarts = nir_iand_imm(b, nir_ushr(b, nir_imm_int(b, DrawCommand::strips), type), 1);
        words[DrawCommand::Restarts] = words[DrawCommand::RestartsVertices] = restarts;
        words[DrawCommand::RestartIndex] = nir_imm_int(b, BITFIELD_MASK(indexBits));
        const uint32_t width = indexBits == 8 ? DrawCommand::indices8 : indexBits == 16 ? DrawCommand::indices16 : DrawCommand::indices32;
        initiator = nir_ior_imm(b, initiator, width);
        words[DrawCommand::Indices] = nir_unpack_64_2x32_split_x(b, indices);
        words[DrawCommand::Indices + 1] = nir_unpack_64_2x32_split_y(b, indices);
        words[DrawCommand::MostIndices] = count;
    } else {
        initiator = nir_ior_imm(b, initiator, DrawCommand::plain);
        words[DrawCommand::drawAt] = nir_imm_int(b, DrawCommand::plainDraw);
        words[DrawCommand::restAt] = nir_imm_int(b, DrawCommand::plainRest);
    }
    words[DrawCommand::Initiator] = initiator;
    return words;
}

// The part of the DispatchCommand at the address COMMAND that says how much to run: THREADS in threadgroups of SIZE, three numbers each.
inline void writeDispatch(nir_builder *b, nir_def *command, nir_def *threads, nir_def *size) {
    nir_def *before = nir_iadd_imm(b, threads, -1), *whole = nir_udiv(b, before, size), *groups = nir_iadd_imm(b, whole, 1);
    auto fields = [&](nir_def *lessOne, uint32_t low) {
        nir_def *word = nir_imm_int(b, low);
        for (unsigned i = 0; i < 3; i++) word = nir_ior(b, word, nir_ishl_imm(b, nir_channel(b, lessOne, i), DispatchCommand::sizeShift[i]));
        return word;
    };
    nir_def *zero = nir_imm_int(b, 0), *t[3], *g[3];
    for (unsigned i = 0; i < 3; i++) t[i] = nir_channel(b, threads, i), g[i] = nir_channel(b, groups, i);
    nir_def *words[] = {
        nir_imm_int(b, DispatchCommand::sizePacket), fields(nir_iadd_imm(b, size, -1), DispatchCommand::dimensions), t[0], zero, t[1], zero, t[2], zero,
        nir_imm_int(b, DispatchCommand::lastSizePacket), fields(nir_isub(b, before, nir_imul(b, whole, size)), 0),
        nir_imm_int(b, DispatchCommand::runPacket), zero, g[0], g[1], g[2],
    };
    static_assert(sizeof words / sizeof *words == sizeof(DispatchCommand::dispatch) / 4);
    nir_def *runs = nir_ine_imm(b, nir_umin(b, nir_umin(b, t[0], t[1]), t[2]), 0);
    for (nir_def *&word : words) word = nir_bcsel(b, runs, word, nir_imm_int(b, nothing));
    storeWords(b, nir_iadd_imm(b, command, offsetof(DispatchCommand, dispatch)), words);
    constexpr uint32_t grid = offsetof(DispatchCommand, grid);
    storeWords(b, nir_iadd_imm(b, command, grid + offsetof(CommandGrid, threads)), t);
    nir_def *shape[] = {nir_channel(b, size, 0), nir_channel(b, size, 1), nir_channel(b, size, 2), g[0], g[1], g[2]};
    storeWords(b, nir_iadd_imm(b, command, grid + offsetof(CommandGrid, threadsPerThreadgroup)), shape);
}

// See MeshRoom, whose address is ROOM. A threadgroup of a single wave runs this.
inline void makeMeshRoom(nir_builder *b, nir_def *room) {
    const auto load = [&](nir_def *address, uint32_t offset, unsigned words) {
        return nir_load_global(b, words, 32, nir_iadd_imm(b, address, offset), .align_mul = words == 2 ? 8u : 4u);
    };
    const auto product = [&](nir_def *grid) {
        const auto side = [&](unsigned i) { return nir_umin_imm(b, nir_channel(b, grid, i), MeshRoom::most + 1); };
        return nir_umin_imm(b, nir_imul(b, nir_umin_imm(b, nir_imul(b, side(0), side(1)), MeshRoom::most + 1), side(2)), MeshRoom::most + 1);
    };
    const auto variable = [&](const glsl_type *type, nir_def *value) {
        nir_variable *v = nir_local_variable_create(b->impl, type, "room");
        nir_store_var(b, v, value, nir_component_mask(value->num_components));
        return v;
    };
    nir_def *draw = nir_pack_64_2x32(b, load(room, offsetof(MeshRoom, draw), 2));
    nir_def *meshes = nir_ine_imm(b, load(room, offsetof(MeshRoom, meshes), 1), 0);
    static_assert(!offsetof(MeshDraw, objects));
    nir_def *part = nir_bcsel(b, meshes, nir_iadd_imm(b, draw, offsetof(MeshDraw, meshes)), draw);
    nir_def *given = load(part, offsetof(MeshThreadgroups, grid), 3);
    nir_variable *grid = variable(glsl_uvec_type(3), given), *total = variable(glsl_uint_type(), product(given));

    nir_push_if(b, nir_ine_imm(b, load(room, offsetof(MeshRoom, launched), 1), 0));
    nir_def *grids = nir_pack_64_2x32(b, load(draw, offsetof(MeshDraw, objects.memory), 2));
    nir_def *objects = load(draw, offsetof(MeshDraw, objects.count), 1);
    nir_variable *done = variable(glsl_uint_type(), nir_imm_int(b, 0));
    nir_store_var(b, total, nir_imm_int(b, 0), 1);
    nir_push_loop(b);
    nir_def *before = nir_load_var(b, done), *launched = nir_load_var(b, total);
    nir_break_if(b, nir_uge(b, before, objects));
    nir_def *object = nir_iadd(b, before, nir_load_subgroup_invocation(b));
    nir_def *own = nir_iadd(b, grids, nir_imul_imm(b, nir_u2u64(b, object), sizeof(MeshGrid)));
    nir_def *exists = nir_ult(b, object, objects), *zero = nir_imm_zero(b, 3, 32);
    nir_push_if(b, exists);
    nir_def *read = load(own, offsetof(MeshGrid, threadgroups), 3);
    nir_pop_if(b, nullptr);
    nir_def *count = product(nir_if_phi(b, read, zero));
    nir_def *first = nir_iadd(b, launched, nir_exclusive_scan(b, count, .reduction_op = nir_op_iadd));
    nir_push_if(b, exists);
    nir_store_global(b, first, nir_iadd_imm(b, own, offsetof(MeshGrid, first)), .align_mul = 4);
    nir_pop_if(b, nullptr);
    nir_store_var(b, total, nir_umin_imm(b, nir_iadd(b, launched, nir_reduce(b, count, .reduction_op = nir_op_iadd)), MeshRoom::most + 1), 1);
    nir_store_var(b, done, nir_iadd(b, before, nir_load_subgroup_size(b)), 1);
    nir_pop_loop(b, nullptr);
    // The grid of a single object is that of its meshes. Theirs find their own places in those of several.
    nir_push_if(b, nir_ieq_imm(b, objects, 1));
    nir_def *only = load(grids, offsetof(MeshGrid, threadgroups), 3);
    nir_push_else(b, nullptr);
    nir_def *row = nir_vec3(b, nir_load_var(b, total), nir_imm_int(b, 1), nir_imm_int(b, 1));
    nir_pop_if(b, nullptr);
    nir_store_var(b, grid, nir_if_phi(b, only, row), 7);
    nir_pop_if(b, nullptr);

    nir_push_if(b, nir_ieq_imm(b, nir_load_subgroup_invocation(b), 0));
    nir_def *threadgroups = nir_load_var(b, total), *none = nir_imm_int(b, 0);
    nir_def *bytes = nir_iadd_imm(b, load(draw, offsetof(MeshDraw, payloadBytes), 1), sizeof(MeshGrid));
    bytes = nir_bcsel(b, meshes, nir_imm_int(b, 4 * DrawCommand::words), bytes);
    nir_def *units = nir_ushr_imm(b, nir_iadd_imm(b, nir_imul(b, threadgroups, bytes), meshUnitBytes - 1), std::countr_zero(meshUnitBytes));
    nir_def *few = nir_uge(b, nir_bcsel(b, meshes, nir_imm_int(b, MeshRoom::mostMeshes), nir_imm_int(b, MeshRoom::most)), threadgroups);
    nir_def *heap = nir_pack_64_2x32(b, load(draw, offsetof(MeshDraw, heap), 2)), *size = load(heap, offsetof(MeshHeap, units), 1);
    units = nir_bcsel(b, few, units, nir_iadd_imm(b, size, 1));                // which says that not all is drawn
    nir_def *place = nir_global_atomic(b, 32, nir_iadd_imm(b, heap, offsetof(MeshHeap, used)), units, .atomic_op = nir_atomic_op_iadd);
    nir_def *fits = nir_uge(b, size, nir_iadd(b, place, units));
    threadgroups = nir_bcsel(b, fits, threadgroups, none);
    nir_def *memory = nir_iadd(b, nir_pack_64_2x32(b, load(draw, offsetof(MeshDraw, memory), 2)), nir_imul_imm(b, nir_u2u64(b, place), meshUnitBytes));
    nir_def *low = nir_unpack_64_2x32_split_x(b, memory), *high = nir_unpack_64_2x32_split_y(b, memory);
    nir_def *sides = nir_bcsel(b, fits, nir_load_var(b, grid), nir_imm_zero(b, 3, 32));
    nir_def *words[] = {low, high, threadgroups, nir_channel(b, sides, 0), nir_channel(b, sides, 1), nir_channel(b, sides, 2)};
    static_assert(sizeof words / sizeof *words == sizeof(MeshThreadgroups) / 4);
    storeWords(b, part, words);
    nir_push_if(b, meshes);
    nir_def *no = nir_imm_int(b, nothing), *some = nir_ine_imm(b, threadgroups, 0);
    nir_def *jump[] = {no, nir_imm_int(b, packet(CP_INDIRECT_BUFFER_CHAIN, 3)), low, high, nir_imul_imm(b, threadgroups, DrawCommand::words)};
    for (nir_def *&word : jump) word = nir_bcsel(b, some, word, no);
    storeWords(b, nir_pack_64_2x32(b, load(draw, offsetof(MeshDraw, jump), 2)), jump);
    nir_pop_if(b, nullptr);
    nir_pop_if(b, nullptr);
}

}  // namespace shader
