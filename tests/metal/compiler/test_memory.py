# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Memory reached by other types than its own: what clears, moves and pointers make of it."""
import struct
import unittest

import air
import lab

DECLARATIONS = ''.join(f'declare void @llvm.memset.p{n}.i64(ptr addrspace({n}), i8, i64, i1)\n' for n in (0, 1, 3)) + ''.join(
    f'declare void @llvm.{name}.p{to}.p{of}.i64(ptr addrspace({to}), ptr addrspace({of}), i64, i1)\n' for name in ('memcpy', 'memmove') for to, of in ((0, 0), (1, 1)))
MEMSET, MOVE = 'call void @llvm.memset.p{0}.i64(ptr addrspace({0}) align {1} {2}, i8 {3}, i64 {4}, i1 false)\n', 'call void @llvm.{0}.p{1}.p{1}.i64(ptr addrspace({1}) align {2} {3}, ptr addrspace({1}) align {2} {4}, i64 {5}, i1 false)\n'


def compile(body, declarations=''):
    return lab.compile(air.assemble(f'''{DECLARATIONS}{declarations}
define void @test(ptr addrspace(1) %b) {{
{body}ret void
}}
!air.kernel = !{{!0}}
!0 = !{{ptr @test, !{{}}, !{{!{{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write"}}}}}}
'''), lab.COMPUTE)


def run(body, words, declarations=''):
    """What one thread makes of the buffer %b that holds these words."""
    nir, header = compile(body, declarations)
    memory = lab.Buffer(struct.pack(f'<{len(words)}i', *words))
    lab.dispatch(nir, header, lab.record(header, lab.Heap(), {0: memory.address}), (1, 1, 1), (1, 1, 1))
    return list(struct.unpack(f'<{len(words)}i', memory.bytes()))


def private(whole, body, words):
    """The same of a private variable %x of that type, as large as the buffer."""
    each = ''.join(f'%o{n} = getelementptr i32, ptr addrspace(1) %b, i64 {n}\n%q{n} = getelementptr i32, ptr %x, i64 {n}\n' for n in range(words))
    fill = ''.join(f'%v{n} = load i32, ptr addrspace(1) %o{n}\nstore i32 %v{n}, ptr %q{n}\n' for n in range(words))
    return f'%x = alloca {whole}, align 16\n{each}{fill}{body}' + ''.join(f'%w{n} = load i32, ptr %q{n}\nstore i32 %w{n}, ptr addrspace(1) %o{n}\n' for n in range(words))


class Clears(unittest.TestCase):
    def test_from_inside_a_variable(self):
        words = list(range(1, 17))
        for whole, start, size, first in (
                ('[16 x i32]', 'getelementptr [16 x i32], ptr %x, i64 0, i64 1', 60, 1), ('[16 x i32]', 'getelementptr i8, ptr %x, i64 8', 20, 2),
                ('[16 x i32]', 'getelementptr i32, ptr %q6, i64 -2', 12, 4), ('[16 x i32]', 'getelementptr [16 x i32], ptr %x, i32 0, i32 %v2', 8, 3),
                ('{ <4 x i32>, <4 x i32>, [2 x <4 x i32>] }', 'getelementptr { <4 x i32>, <4 x i32>, [2 x <4 x i32>] }, ptr %x, i32 0, i32 1', 32, 4),
                ('[4 x <4 x float>]', 'getelementptr [4 x <4 x float>], ptr %x, i32 0, i32 1, i32 2', 24, 6)):
            with self.subTest(f'{start}, {size} bytes'):
                got = run(private(whole, f'%p = {start}\n' + MEMSET.format(0, 4, '%p', 0, size), 16), words)
                self.assertEqual([0 if first <= n < first + size // 4 else w for n, w in enumerate(words)], got)

    def test_of_much_memory(self):
        """A loop: the back end's time grows with the square of the instructions."""
        self.assertLess(len(compile(MEMSET.format(1, 4, '%b', 0, 1 << 15))[0]), 1 << 14)
        words = list(range(1, 301))
        for size in (256, 1000, 1028):
            for byte in (0, 0x5a):
                with self.subTest(f'{size} bytes of {byte}'):
                    want = [0x01010101 * byte] * (size // 4) + words[size // 4:]
                    self.assertEqual(want, run(MEMSET.format(1, 4, '%b', byte, size), words))
                    self.assertEqual(want, run(private('[300 x i32]', MEMSET.format(0, 4, '%x', byte, size), 300), words))


class Moves(unittest.TestCase):
    def test_onto_themselves(self):
        for count in (9, 300):
            words = list(range(1, count + 1))
            for to, of in ((1, 0), (0, 1), (5, 0), (0, 5)):
                size = 4 * (count - max(to, of))
                want = list(words)
                want[to:to + size // 4] = words[of:of + size // 4]
                pointers = f'%to = getelementptr i32, ptr addrspace(%) %, i64 {to}\n%of = getelementptr i32, ptr addrspace(%) %, i64 {of}\n'
                with self.subTest(f'{size} bytes from {of} to {to}'):
                    move = pointers.replace('addrspace(%) %', 'addrspace(1) %b') + MOVE.format('memmove', 1, 4, '%to', '%of', size)
                    self.assertEqual(want, run(move, words))
                    if count < 100:
                        move = pointers.replace('addrspace(%) %', '%x') + MOVE.format('memmove', 0, 4, '%to', '%of', size)
                        self.assertEqual(want, run(private(f'[{count} x i32]', move, count), words))

    def test_of_much_memory(self):
        source = '%of = getelementptr i32, ptr addrspace(1) %b, i64 300\n' + MOVE.format('memcpy', 1, 4, '%b', '%of', '{}')
        self.assertLess(len(compile(source.format(1 << 15))[0]), 1 << 14)
        words = list(range(600))
        self.assertEqual(words[300:557] + words[257:], run(source.format(4 * 257), words))


if __name__ == '__main__':
    unittest.main()
