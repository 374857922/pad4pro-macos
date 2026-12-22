// SPDX-License-Identifier: BSD-2-Clause-Patent
// Runs at build time. Prints Turnip's builtin shaders as the header of its turnip-builtin-shaders option.
#include <cstdio>
#include "../shader_abi.h"
#include "tu_clear_blit.h"
#include "tu_device.h"
#include "util/blob.h"

static size_t print(unsigned index, const struct ir3_shader_variant *shader) {
    struct blob blob;
    blob_init(&blob);
    ir3_blob_write writer{&blob};
    writer.variant(shader);
    printf("alignas(8) static const uint8_t tu_builtin_shader_%u[] = {", index);
    for (size_t i = 0; i < blob.size; i++)
        printf("%u,", blob.data[i]);
    printf("};\n");
    const size_t size = blob.size;
    blob_finish(&blob);
    return size;
}

int main() {
    const struct fd_dev_id id = {.chip_id = shader::chipID};
    const struct fd_dev_info info = fd_dev_info(&id);
    const struct tu_compiler_options options = {};
    struct tu_compiler compiler;
    if (tu_compiler_init(&compiler, &id, &info, &options, info.props.max_sets - 1, info.props.supports_double_threadsize, shader::ucheTrapBase,
                         vk_default_allocator()) != VK_SUCCESS)
        return 1;

    // The shaders are stored as the structures in memory, so the two compilers must lay them out alike.
    printf("static_assert(sizeof(struct ir3_shader_variant) == %zu && sizeof(struct ir3_const_state) == %zu);\n",
           sizeof(struct ir3_shader_variant), sizeof(struct ir3_const_state));
    size_t sizes[GLOBAL_SH_COUNT + 1];
    for (unsigned i = 0; i < GLOBAL_SH_COUNT; i++)
        sizes[i] = print(i, tu_global_shader(compiler.ir3, static_cast<enum global_shader>(i)));
    sizes[GLOBAL_SH_COUNT] = print(GLOBAL_SH_COUNT, tu_empty_fs(compiler.ir3));
    printf("static const struct { const uint8_t *data; size_t size; } tu_builtin_shaders[] = {\n");
    for (unsigned i = 0; i <= GLOBAL_SH_COUNT; i++)
        printf("{tu_builtin_shader_%u, %zu},\n", i, sizes[i]);
    printf("};\n");
}
