// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
struct nir_shader;

namespace compiler {

// Every GPU that Apple makes has simdgroups of 32 threads, and its libraries write that number into their kernels.
constexpr unsigned simdgroupThreads = 32;

// Makes a subgroup of the NIR one of so many threads, where the hardware runs waves of a multiple of that. Both are powers of two.
void splitWaves(nir_shader *, unsigned wave, unsigned threads);

}  // namespace compiler
