// SPDX-License-Identifier: BSD-2-Clause-Patent
// How shaders write commands into memory, see shader::Commands: the ones the compiler makes of a client's functions, and the backend's own.
#pragma once
#include "compiler/nir/nir_builder.h"
#include "shader_abi.h"

#include <algorithm>
#include <span>

namespace shader {

inline void storeWords(nir_builder *b, nir_def *address, std::span<nir_def *const> words) {
    for (size_t i = 0; i < words.size(); i += 4)
        nir_store_global(b, nir_vec(b, const_cast<nir_def **>(&words[i]), unsigned(std::min<size_t>(words.size() - i, 4))), nir_iadd_imm(b, address, 4 * i), .align_mul = 4);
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

}  // namespace shader
