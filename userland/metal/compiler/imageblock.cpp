// SPDX-License-Identifier: BSD-2-Clause-Patent
// Tile functions: compute functions that a render pass runs between its draws, a threadgroup for each tile, and the imageblocks by which they
// reach the attachments there.
#include "builtins.h"

namespace compiler {

nir_def *tileWords(nir_builder *b, const shader::Arguments &arguments, uint32_t offset, unsigned words) {
    nir_def *tiles = loadRecord(b, shader::Stage::Compute, arguments.drawOffset() + offsetof(shader::TileArguments, tiles), 2);
    return loadArguments(b, nir_pack_64_2x32(b, tiles), offset, words);
}

// What Turnip cannot know of a tile function's grid, which is the pass. The hardware numbers the tiles that it renders at a time from zero.
static bool readTiles(nir_builder *b, nir_intrinsic_instr *i, void *data) {
    auto &arguments = *static_cast<const shader::Arguments *>(data);
    b->cursor = nir_after_instr(&i->instr);
    auto deep = [&](nir_def *two, int depth) { return nir_vector_insert_imm(b, nir_pad_vector(b, two, 3), nir_imm_int(b, depth), 2); };
    switch (i->intrinsic) {
    case nir_intrinsic_load_workgroup_size:
        nir_def_replace(&i->def, nir_u2uN(b, deep(loadRecord(b, shader::Stage::Compute, arguments.drawOffset() + offsetof(shader::TileArguments, threads), 2), 1), i->def.bit_size));
        return true;
    case nir_intrinsic_load_num_workgroups:
        nir_def_replace(&i->def, nir_u2uN(b, deep(tileWords(b, arguments, offsetof(shader::Tiles, count), 2), 1), i->def.bit_size));
        return true;
    case nir_intrinsic_load_workgroup_id:
        nir_def_rewrite_uses_after(&i->def, nir_iadd(b, &i->def, deep(tileWords(b, arguments, offsetof(shader::Tiles, first), 2), 0)));
        return true;
    default: return false;
    }
}

// A tile function's quads are two threads wide and high. In that mode the hardware counts through blocks of 4 by 4 threads, or of 2 where the
// threadgroup is no multiple of 4.
nir_def *Translator::tileThread() {
    nir_def *size = nir_ushr_imm(&b, nir_load_workgroup_size(&b), 1), *at = nir_load_local_invocation_id(&b), *quad = nir_ushr_imm(&b, at, 1);
    nir_def *shift = nir_isub_imm(&b, 1, nir_iand_imm(&b, size, 1));      // of blocks, in quads
    nir_def *within = nir_iand(&b, quad, shift), *block = nir_ushr(&b, quad, shift), *blocks = nir_ushr(&b, size, shift);
    auto x = [&](nir_def *v) { return nir_channel(&b, v, 0); };
    auto y = [&](nir_def *v) { return nir_channel(&b, v, 1); };
    nir_def *index = nir_iadd(&b, nir_imul(&b, y(block), x(blocks)), x(block));
    index = nir_ior(&b, nir_ishl(&b, index, y(shift)), y(within));
    index = nir_ior(&b, nir_ishl(&b, index, x(shift)), x(within));
    return nir_ior(&b, nir_ishl_imm(&b, index, 2), nir_ior(&b, nir_ishl_imm(&b, nir_iand_imm(&b, y(at), 1), 1), nir_iand_imm(&b, x(at), 1)));
}

void Translator::placeTiles() {
    shader->info.derivative_group = DERIVATIVE_GROUP_QUADS;
    const nir_lower_compute_system_values_options withoutBase{};
    NIR_PASS(_, shader, nir_lower_compute_system_values, &withoutBase);
    NIR_PASS(_, shader, nir_shader_intrinsics_pass, readTiles, nir_metadata_control_flow, &stage.arguments);
}

// ---- implicit layouts: the attachments themselves

namespace {

struct Texel {
    unsigned attachment;
    nir_def *at;                                       // in the pass
};
Texel texelOf(const Call &c, unsigned first) {         // the operands from there: the attachment, the coordinate in the tile
    if (!c.t.isTile()) c.refuse("is only there in a tile function of a render pass");
    if (c.t.key.samples > 1)
        c.refuse("is not supported in a pass with " + std::to_string(c.t.key.samples) + " samples a pixel, of which the GPU's compute functions cannot write one");
    const unsigned attachment = c.immediate(first);
    if (attachment > 7) c.refuse("names colour attachment " + std::to_string(attachment) + ", above Metal's limit");
    auto *b = c.b();
    nir_def *tile = nir_trim_vector(b, nir_load_workgroup_id(b), 2), *size = tileWords(b, c.t.stage.arguments, offsetof(shader::Tiles, size), 2);
    return {attachment, nir_pad_vec4(b, nir_iadd(b, nir_imul(b, tile, size), nir_u2u32(b, c.def(first + 1))))};
}

nir_alu_type numberOf(const llvm::Type *t, unsigned bits) { return nir_alu_type((t->isFPOrFPVectorTy() ? nir_type_float : nir_type_uint) | bits); }

}  // namespace

// (attachment, coordinate, sample or colour, which of them)
Value loadImageblock(const Call &c) {
    auto *b = c.b();
    auto *t = c.call.getType();
    const Texel texel = texelOf(c, 0);
    c.t.stage.readsAttachments |= 1u << texel.attachment;
    nir_def *zero = nir_imm_int(b, 0);
    nir_def *color = nir_image_load(b, 4, 32, nir_imm_int(b, texel.attachment), texel.at, zero, zero, .image_dim = GLSL_SAMPLER_DIM_2D,
                                    .dest_type = numberOf(t, 32));
    return {c.t.fit(c.t.decoded(texel.attachment, color), t)};
}

// (value, attachment, coordinate, sample or colour, which of them), or the last a mask of samples
Value storeImageblock(const Call &c) {
    auto *b = c.b();
    auto *t = c.operand(0)->getType();
    const Texel texel = texelOf(c, 1);
    c.t.stage.writesAttachments |= 1u << texel.attachment;
    nir_def *zero = nir_imm_int(b, 0), *color = c.t.encoded(texel.attachment, c.def(0));
    if (color->bit_size < 16) color = nir_u2u32(b, color);
    auto store = [&] {
        nir_image_store(b, nir_imm_int(b, texel.attachment), texel.at, zero, nir_pad_vec4(b, color), zero, .image_dim = GLSL_SAMPLER_DIM_2D,
                        .access = ACCESS_NON_READABLE, .src_type = numberOf(t, color->bit_size));
    };
    if (c.name.contains(".mask.")) c.t.when(nir_test_mask(b, c.def(3), 1), store);
    else store();
    return {};
}

// ---- explicit layouts: threadgroup memory

PixelBlock::PixelBlock(const Call &c) : mode(nir_var_mem_shared) {
    const shader::Arguments &arguments = c.t.stage.arguments;
    if (!(arguments.threadgroupBuffers >> shader::imageblockMemory)) c.refuse("is only there in a function with an imageblock");
    auto *b = c.b();
    nir_def *word = c.t.recordWords(arguments.threadgroupOffset(shader::imageblockMemory), 1);
    start = nir_ishl_imm(b, nir_iand_imm(b, word, 0x7ff), 4);
    for (unsigned i = 0; i < 2; ++i) size[i] = nir_iadd_imm(b, nir_ubitfield_extract_imm(b, word, 11 + 10 * i, 10), 1);
    pixelBytes = nir_imm_int(b, c.t.stage.imageblockBytes);
    rowBytes = nir_imul(b, size[0], pixelBytes);
}

nir_def *PixelBlock::at(nir_builder *b, nir_def *x, nir_def *y) const {
    return nir_iadd(b, start, nir_u2uN(b, nir_iadd(b, nir_imul(b, y, rowBytes), nir_imul(b, x, pixelBytes)), start->bit_size));
}

// (coordinate, sample or colour, which of them): the address of the pixel
Value imageblockData(const Call &c) {
    auto *b = c.b();
    nir_def *place = nir_u2u32(b, c.def(0));
    return {PixelBlock(c).at(b, nir_channel(b, place, 0), nir_channel(b, place, 1))};
}

Value imageblockSize(const Call &c) {
    const bool height = c.name == "get_imageblock_height";
    nir_def *size = c.t.isTile() ? tileWords(c.b(), c.t.stage.arguments, offsetof(shader::Tiles, size) + 4 * height, 1) : PixelBlock(c).size[height];
    return {c.t.fit(size, c.call.getType())};
}

}  // namespace compiler
