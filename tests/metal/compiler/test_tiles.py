# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Tile functions, and their imageblocks."""
import struct
import unittest

import air
import lab

RGBA8, RGBA32F, RGBA32UI, WIDE, HIGH, TILE = 37, 109, 107, 64, 48, 16
IMAGEBLOCK = ('%"struct.metal::_imageblock_base" %block', '!"air.imageblock", !"implicit"')
AT = ('<2 x i16> %at', '!"air.thread_position_in_threadgroup"')
DECLARATIONS = '''%"struct.metal::_imageblock_base" = type { ptr addrspace(4) }
declare <4 x float> @air.load.implicit_imageblock.v4f32(i32, <2 x i16>, i32, i16)
declare <4 x i32> @air.load.implicit_imageblock.v4i32(i32, <2 x i16>, i32, i16)
declare void @air.store.implicit_imageblock.v4f32(<4 x float>, i32, <2 x i16>, i32, i16)
declare void @air.store.implicit_imageblock.v4i32(<4 x i32>, i32, <2 x i16>, i32, i16)
declare void @air.store.implicit_imageblock.mask.v4f32(<4 x float>, i32, <2 x i16>, i16)
declare i16 @air.get_imageblock_width()
declare i16 @air.get_imageblock_height()
declare void @air.wg.barrier(i32, i32)
'''


def function(body, inputs):
    """inputs: (parameter, metadata)."""
    metadata = ', '.join(f'!{{i32 {n}, {m}}}' for n, (_, m) in enumerate(inputs))
    return f'{DECLARATIONS}\ndefine void @tile({", ".join(p for p, _ in inputs)}) {{\n{body}\nret void\n}}\n!air.kernel = !{{!0}}\n!0 = !{{ptr @tile, !{{}}, !{{{metadata}}}}}\n'


class Tiles(unittest.TestCase):
    def attachment(self, index, fmt, texels):
        heap = lab.Heap()
        heap.next = 100 + 2 * index
        slot = heap.texture(1, fmt, len(texels) // (WIDE * HIGH), WIDE, HIGH)
        lab.upload(slot, texels)
        lab.gpu().gpu_attach(index, slot)
        return slot

    def run_tiles(self, source, buffers=None, parts=(((0, 0), (4, 3)),), threads=(TILE, TILE), **key):
        """PARTS: the first tile and the count of those that the GPU renders at a time."""
        nir, header = lab.compile(air.assemble(source), lab.COMPUTE, samples=1, **key)
        for first, count in parts:
            tiles = lab.Buffer(struct.pack('<10I', *count, 1, 0, *first, TILE, TILE, WIDE // TILE, HIGH // TILE))
            lab.dispatch(nir, header, lab.record(header, lab.Heap(), buffers, tiles=(tiles.address, *threads)), (*count, 1), (*threads, 1))
        return header

    def test_a_tile_reads_and_writes_its_attachments(self):
        """Each thread trades its pixel with the one across the tile, some tiles at a time and through a barrier."""
        value = [(x, y, 7 * x + y, 1) for y in range(HIGH) for x in range(WIDE)]
        first, second = self.attachment(0, RGBA32F, air.pack('<4 x float>', value)), self.attachment(2, RGBA32UI, bytes(16 * WIDE * HIGH))
        header = self.run_tiles(function(f'''%other = sub <2 x i16> <i16 {TILE - 1}, i16 {TILE - 1}>, %at
%c = call <4 x float> @air.load.implicit_imageblock.v4f32(i32 0, <2 x i16> %other, i32 0, i16 0)
call void @air.wg.barrier(i32 8, i32 1)
call void @air.store.implicit_imageblock.v4f32(<4 x float> %c, i32 0, <2 x i16> %at, i32 0, i16 0)
call void @air.wg.barrier(i32 8, i32 1)
%d = call <4 x float> @air.load.implicit_imageblock.v4f32(i32 0, <2 x i16> %at, i32 0, i16 0)
%i = fptoui <4 x float> %d to <4 x i32>
call void @air.store.implicit_imageblock.v4i32(<4 x i32> %i, i32 2, <2 x i16> %at, i32 0, i16 0)''', [IMAGEBLOCK, AT]),
                                parts=(((0, 0), (3, 2)), ((3, 0), (1, 2)), ((0, 2), (3, 1)), ((3, 2), (1, 1))))
        self.assertEqual((1, 5), (header.readsAttachments & ~4, header.writesAttachments))
        want = [value[(y // TILE * TILE + TILE - 1 - y % TILE) * WIDE + x // TILE * TILE + TILE - 1 - x % TILE] for y in range(HIGH) for x in range(WIDE)]
        self.assertEqual(want, air.unpack('<4 x float>', lab.download(first, 16 * WIDE * HIGH)))
        self.assertEqual(want, air.unpack('<4 x i32>', lab.download(second, 16 * WIDE * HIGH)))

    def test_a_mask_without_the_sample_writes_nothing(self):
        target = self.attachment(1, RGBA8, bytes(4 * WIDE * HIGH))
        self.run_tiles(function('''%x = extractelement <2 x i16> %at, i32 0
call void @air.store.implicit_imageblock.mask.v4f32(<4 x float> <float 1.0, float 1.0, float 1.0, float 1.0>, i32 1, <2 x i16> %at, i16 %x)''', [IMAGEBLOCK, AT]))
        self.assertEqual(b''.join(bytes(4) if x % 2 == 0 else b'\xff' * 4 for x in range(WIDE)) * HIGH, lab.download(target, 4 * WIDE * HIGH))

    def test_colours_go_through_the_curve_of_srgb(self):
        """What the hardware leaves to the function: the attachment looks as if it held plain numbers. Alpha is one."""
        texels = bytes((3 * n + c) % 256 for n in range(WIDE * HIGH) for c in range(4))
        target, linear = self.attachment(0, RGBA8, texels), self.attachment(1, RGBA32F, bytes(16 * WIDE * HIGH))
        self.run_tiles(function('''%c = call <4 x float> @air.load.implicit_imageblock.v4f32(i32 0, <2 x i16> %at, i32 0, i16 0)
call void @air.store.implicit_imageblock.v4f32(<4 x float> %c, i32 0, <2 x i16> %at, i32 0, i16 0)
call void @air.store.implicit_imageblock.v4f32(<4 x float> %c, i32 1, <2 x i16> %at, i32 0, i16 0)''', [IMAGEBLOCK, AT]), srgb_colors=1)
        self.assertEqual(texels, lab.download(target, 4 * WIDE * HIGH))
        for got, codes in zip(air.unpack('<4 x float>', lab.download(linear, 16 * WIDE * HIGH)), struct.iter_unpack('4B', texels)):
            for c, code in enumerate(codes):
                x = code / 255
                self.assertAlmostEqual(x if c == 3 else x / 12.92 if x <= 0.04045 else ((x + 0.055) / 1.055) ** 2.4, got[c], places=5)

    def test_the_grid_is_the_pass(self):
        """With fewer threads than pixels, and tiles that the GPU numbers from zero."""
        names = {'threadgroup_position_in_grid': '<3 x i32>', 'threadgroups_per_grid': '<3 x i32>', 'threads_per_grid': '<3 x i32>', 'threads_per_threadgroup': '<3 x i32>',
                 'thread_index_in_threadgroup': 'i32', 'thread_index_in_quadgroup': 'i32', 'quadgroup_index_in_threadgroup': 'i32', 'quadgroups_per_threadgroup': 'i32'}
        body = '''%px = extractelement <3 x i32> %place, i32 0
%py = extractelement <3 x i32> %place, i32 1
%row = mul i32 %py, 64
%n = add i32 %row, %px
%w = call i16 @air.get_imageblock_width()
%h = call i16 @air.get_imageblock_height()
%o0 = getelementptr <4 x i32>, ptr addrspace(1) %b0, i32 %n
%wide = zext i16 %w to i32
%high = zext i16 %h to i32
%s0 = insertelement <4 x i32> undef, i32 %wide, i32 0
%s1 = insertelement <4 x i32> %s0, i32 %high, i32 1
%s2 = shufflevector <4 x i32> %s1, <4 x i32> zeroinitializer, <4 x i32> <i32 0, i32 1, i32 4, i32 4>
store <4 x i32> %s2, ptr addrspace(1) %o0
''' + ''.join(f'%o{n + 1} = getelementptr {t}, ptr addrspace(1) %b{n + 1}, i32 %n\nstore {t} %v{n}, ptr addrspace(1) %o{n + 1}\n' for n, t in enumerate(names.values()))
        inputs = [IMAGEBLOCK, ('<3 x i32> %place', '!"air.thread_position_in_grid"')]
        inputs += [(f'ptr addrspace(1) %b{n}', f'!"air.buffer", !"air.location_index", i32 {n}, i32 1, !"air.read_write"') for n in range(len(names) + 1)]
        inputs += [(f'{t} %v{n}', f'!"air.{name}"') for n, (name, t) in enumerate(names.items())]
        out = [lab.Buffer(bytes(16 * 64 * 24)) for _ in range(len(names) + 1)]
        self.run_tiles(function(body, inputs), {n: o.address for n, o in enumerate(out)}, parts=(((1, 0), (3, 3)), ((0, 0), (1, 3))), threads=(8, 4))
        size, *got = [air.unpack(t, o.bytes()) for t, o in zip(['<4 x i32>', *names.values()], out)]
        for y in range(12):
            for x in range(32):
                n = 64 * y + x
                self.assertEqual(((TILE, TILE, 0, 0), (x // 8, y // 4, 0), (4, 3, 1), (32, 12, 1), (8, 4, 1)), (size[n], *(g[n] for g in got[:4])), (x, y))
                self.assertEqual(8, got[7][n])
                self.assertEqual((got[4][n] // 4, got[4][n] % 4, y % 2 * 2 + x % 2), (got[6][n], got[4][n] % 4, got[4][n] % 4))
                self.assertEqual(got[4][n] // 4, got[4][64 * (y // 2 * 2) + x // 2 * 2] // 4)
        self.assertEqual(list(range(32)), sorted(got[4][64 * y + x] for y in range(4) for x in range(8)))

    def test_what_is_not_there_is_named(self):
        body = 'call void @air.store.implicit_imageblock.v4f32(<4 x float> zeroinitializer, i32 0, <2 x i16> %at, i32 0, i16 0)'
        source = air.assemble(function(body, [IMAGEBLOCK, AT]))
        for samples, why in ((0, 'tile function'), (4, 'samples')):
            with self.assertRaisesRegex(lab.Refused, why):
                lab.compile(source, lab.COMPUTE, samples=samples)


if __name__ == '__main__':
    unittest.main()
