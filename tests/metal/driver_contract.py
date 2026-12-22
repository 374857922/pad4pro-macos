#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The Metal driver against the macOS it is loaded into: every method that a protocol of its objects requires is one the driver
implements, one its base class answers, or one the driver refuses by name (REFUSED in Device.h); every method has the argument types
the system calls it with; and everything the driver imports is there.

  driver_contract.py SHARED_CACHE_DIRECTORY NATIVE_ADRENO_METAL [--list]

NATIVE_ADRENO_METAL is what tools/build-support/metal_driver.py links, with its symbols."""
from collections import Counter
from pathlib import Path
import re
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from objc_images import LinkedImage, SharedCache  # noqa: E402

METAL, TOOLS = 'Metal.framework/Versions/A/Metal', 'MetalTools.framework/Versions/A/MetalTools'

# The driver's class, the class of Metal.framework it derives from, and the protocols it stands for.
OBJECTS = {
    'AdrenoDevice': ('_MTLDevice', 'MTLDeviceSPI'),
    'AdrenoQueue': ('_MTLCommandQueue', 'MTLCommandQueueSPI'),
    'AdrenoCommandBuffer': ('_MTLCommandBuffer', 'MTLCommandBufferSPI'),
    'AdrenoRenderEncoder': ('_MTLCommandEncoder', 'MTLRenderCommandEncoderSPI'),
    'AdrenoParallelRenderEncoder': ('_MTLParallelRenderCommandEncoder', 'MTLParallelRenderCommandEncoderSPI'),
    'AdrenoComputeEncoder': ('_MTLCommandEncoder', 'MTLComputeCommandEncoderSPI'),
    'AdrenoBlitEncoder': ('_MTLCommandEncoder', 'MTLBlitCommandEncoderSPI'),
    'AdrenoBuffer': ('_MTLResource', 'MTLBufferSPI'),
    'AdrenoTexture': ('_MTLResource', 'MTLTextureSPI'),
    'AdrenoHeap': ('_MTLHeap', 'MTLHeapSPI'),
    'AdrenoSampler': ('_MTLSamplerState', 'MTLSamplerStateSPI'),
    'AdrenoDepthStencil': ('_MTLDepthStencilState', 'MTLDepthStencilStateSPI'),
    'AdrenoRenderPipeline': ('_MTLRenderPipelineState', 'MTLRenderPipelineStateSPI'),
    'AdrenoComputePipeline': ('_MTLComputePipelineState', 'MTLComputePipelineStateSPI'),
    'AdrenoArgumentEncoder': ('_MTLIndirectArgumentEncoder', 'MTLArgumentEncoder'),
    'AdrenoEvent': ('_MTLObjectWithLabel', 'MTLSharedEventSPI'),
    'AdrenoFence': ('_MTLFence', 'MTLFenceSPI'),
    'AdrenoResidencySet': ('_MTLObjectWithLabel', 'MTLResidencySetSPI'),
    'AdrenoIndirectCommands': ('_MTLResource', 'MTLIndirectCommandBufferSPI'),
    # Their SPI reads a command back, which only debuggers do.
    'AdrenoIndirectRenderCommand': ('_MTLIndirectRenderCommand', 'MTLIndirectRenderCommand'),
    'AdrenoIndirectComputeCommand': ('_MTLIndirectComputeCommand', 'MTLIndirectComputeCommand'),
}
PARENTS = {'AdrenoBuffer': 'AdrenoResource', 'AdrenoTexture': 'AdrenoResource'}


class Contract:
    def __init__(self, cache):
        self.cache = cache
        metal = cache.image(METAL)
        self.protocols = {**cache.protocols(cache.image(TOOLS)), **cache.protocols(metal)}
        self.classes = {name: (parent, methods) for name, parent, methods in cache.classes(metal)}

    def required(self, name, seen=()):
        """{selector: encoding} of a protocol and the ones it inherits."""
        if name == 'NSObject' or name not in self.protocols or name in seen:
            return {}
        parents, methods, _ = self.protocols[name]
        found = {selector: encoding for selector, encoding, _ in methods}
        for parent in parents:
            found = {**self.required(parent, (*seen, name)), **found}
        return found

    def base_methods(self, name):
        """{selector: (encoding, implementation)} of a class and its ancestors in Metal.framework."""
        found = {}
        while name in self.classes:
            parent, methods = self.classes[name]
            for selector, encoding, implementation in methods:
                found.setdefault(selector, (encoding, implementation))
            name = self.cache.class_at(parent)[0] if parent else None
        return found

    def raises(self, implementation):
        """Whether a method does nothing but complain that it is not implemented."""
        for i in range(40):
            word = self.cache.word(implementation + 4 * i)
            if word & 0x7c000000 == 0x14000000:        # b, bl
                offset = ((word & 0x3ffffff) ^ 1 << 25) - (1 << 25)
                if self.cache.message_sent(implementation + 4 * (i + offset)) == 'doesNotRecognizeSelector:':
                    return True
                if word >> 31 == 0:
                    return False
            if word in (0xd65f03c0, 0xd65f0fff):       # ret, retab
                return False
        return False


def driver_methods(image):
    """{class: {selector: whether it is refused}}, by the names the compiler gives methods and the section REFUSED puts them in."""
    listing = subprocess.run(['llvm-nm', '-m', str(image)], check=True, capture_output=True, text=True).stdout
    found = {}
    for section, owner, selector in re.findall(r'\(__TEXT,(\w+)\) .*-\[(\w+)(?:\(\w+\))? ([\w:]+)\]', listing):
        found.setdefault(owner, {})[selector] = section == '__refused'
    return found


def normalized(encoding):
    # The names of classes and structures and const do not change how an argument is passed.
    return re.sub(r'"[^"]*"|(?<=[\^{])\w+(?==)|r', '', encoding).replace('{=', '{?=')


def coverage(contract, driver, listing):
    problems = []
    for owner, (base, protocol) in OBJECTS.items():
        own = {**driver.get(PARENTS.get(owner), {}), **driver.get(owner, {})}
        inherited = contract.base_methods(base)
        required = contract.required(protocol)
        if not required:
            problems.append(f'{owner}: the system has no protocol {protocol}')
        counts = Counter()
        for selector in sorted(required):
            if selector in own:
                kind = 'refused' if own[selector] else 'implemented'
            elif selector in inherited and not contract.raises(inherited[selector][1]):
                kind = 'inherited'
            else:
                kind = 'missing'
                problems.append(f'{owner}: {selector} is {"left raising" if selector in inherited else "missing"}')
            counts[kind] += 1
            if listing:
                print(f'{owner}\t{kind}\t{selector}')
        print(f'{owner}: ' + ', '.join(f'{count} {kind}' for kind, count in sorted(counts.items())), file=sys.stderr)
    return problems


def encodings(contract, image):
    problems = []
    for owner, methods in LinkedImage(image).methods_by_class().items():
        base, protocol = OBJECTS.get(owner, (None, None))
        if not base:
            continue
        system = {selector: encoding for selector, (encoding, _) in contract.base_methods(base).items()}
        for _, required, optional in (contract.protocols[p] for p in ancestry(contract, protocol)):
            system.update({selector: encoding for selector, encoding, _ in required + optional})
        for selector, encoding in methods.items():
            if selector in system and normalized(encoding) != normalized(system[selector]):
                problems.append(f'-[{owner} {selector}] is {encoding}, the system has {system[selector]}')
    return problems


def ancestry(contract, protocol):
    pending, found = [protocol], []
    while pending:
        name = pending.pop()
        if name in contract.protocols and name not in found:
            found.append(name)
            pending += contract.protocols[name][0]
    return found


def imports(cache, image):
    dump = subprocess.run(['llvm-nm', '-m', '--undefined-only', str(image)], check=True, capture_output=True, text=True).stdout
    libraries = subprocess.run(['llvm-objdump', '--macho', '--dylibs-used', str(image)], check=True, capture_output=True, text=True).stdout
    paths = re.findall(r'^\t(\S+) \(compat', libraries, re.M)
    problems = [f'the system has no library {path}' for path in paths if path not in cache.images]
    available = set().union(*(cache.exports(path) for path in paths if path in cache.images))
    wanted = [line.split('external ')[1].split()[0] for line in dump.splitlines() if '(from' in line]
    return problems + [f'the system does not export {name}' for name in wanted if name not in available]


def main():
    arguments = [argument for argument in sys.argv[1:] if argument != '--list']
    if len(arguments) != 2:
        raise SystemExit(__doc__)
    cache, image = SharedCache(arguments[0]), Path(arguments[1])
    contract = Contract(cache)
    problems = coverage(contract, driver_methods(image), '--list' in sys.argv) + encodings(contract, image) + imports(cache, image)
    for problem in problems:
        print(problem, file=sys.stderr)
    return bool(problems)


if __name__ == '__main__':
    sys.exit(main())
