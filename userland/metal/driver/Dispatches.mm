// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "Dispatches.h"
#import "IndirectCommands.h"

#include <algorithm>

Dispatches::Dispatches(Recording &recording, Copies &copies, bool serial) : _recording(recording), _copies(copies), _serial(serial) {}

void Dispatches::setPipeline(AdrenoComputePipeline *pipeline) {
    if (pipeline == _pipeline) return;
    _recording.upkeep.retain(pipeline);
    _pipeline = pipeline;
    _arguments.rewrite();
}
void Dispatches::setBuffer(AdrenoBuffer *buffer, NSUInteger offset, NSUInteger index) {
    _recording.upkeep.retain(buffer);
    arguments.setBuffer(buffer, offset, index);
}
void Dispatches::setThreadgroupMemory(NSUInteger bytes, NSUInteger index) {
    _threadgroupBytes[index] = uint32_t(bytes);
    _arguments.rewrite();
}
void Dispatches::setStageInRegion(const MTLRegion &region) {
    _grid.region = packed(region);
    _region = 0;
    _regionMemory = nil;
    _arguments.rewrite();
}
void Dispatches::setStageInRegion(uint64_t address, AdrenoMemory *memory) {
    static_assert(sizeof(MTLStageInRegionIndirectArguments) == sizeof(shader::Region));
    _region = address;
    _regionMemory = memory;
}

// Brings a copy up to date, once: nothing but a dispatch of this encoder that has the rows as a buffer could change them after that.
void Dispatches::refresh(AdrenoTexture *texture, bool written) {
    if (!_copies.add(texture, written)) return;
    [texture refreshIn:_recording];
    _recording.hazards.beginScope();
}
void Dispatches::refreshCopies(const shader::Arguments &used) {
    _arguments->forEachCopy(used, [&](AdrenoTexture *__unsafe_unretained texture, bool written) { refresh(texture, written); });
}

void Dispatches::push(uint32_t offset, uint64_t address) {
    vkCmdPushConstants(_recording.commands(), _recording.device->_gpu->layout, VK_SHADER_STAGE_ALL, offset, sizeof address, &address);
}

// Puts a dispatch that has USED of the arguments, and reads INDIRECT before that, after everything it depends on. FROMMEMORY says that the
// command processor reads something, whether or not a resource is known that has it.
void Dispatches::order(const shader::Arguments &used, bool fromMemory, AdrenoMemory *indirect) {
    Hazards &hazards = _recording.hazards;
    if (_serial) hazards.beginScope();
    _arguments->forEachMemory(used, [&](AdrenoMemory *__unsafe_unretained memory, bool written) {
        hazards.access(memory, bit(UnitCompute), written ? bit(UnitCompute) : 0);
    });
    hazards.access(_indirect);
    if (fromMemory || _region) hazards.readArguments();
    for (AdrenoMemory *__unsafe_unretained arguments : {indirect, _regionMemory})
        if (arguments) hazards.access(arguments, bit(UnitCommand), 0);
}

// A dispatch that comes next finds at TO the region that is in memory now.
void Dispatches::copyRegion(uint64_t to) {
    Barrier barrier;
    barrier.add(bit(UnitTransfer), bit(UnitCompute));
    adreno::copyArguments(_recording.commands(), _region, to, sizeof(shader::Region) / sizeof(uint32_t));
    record(_recording.commands(), barrier);
}

void Dispatches::dispatch(const adreno::Dispatch &asked, AdrenoMemory *indirect) {
    if (!_pipeline) return _recording.fail(@"a dispatch without a compute pipeline");
    if (_arguments.changed()) _coded = [_pipeline pipelineForCodedTextures:_arguments->coded(_pipeline->_kernel.arguments) in:_recording];
    const uint32_t *size = asked.threadsPerThreadgroup;
    AdrenoComputePipeline *fitting = [_coded pipelineForThreadgroup:MTLSizeMake(size[0], size[1], size[2]) in:_recording];
    if (!fitting) return;
    const shader::Arguments &used = fitting->_kernel.arguments;
    VkCommandBuffer commands = _recording.commands();

    refreshCopies(used);
    if (fitting != _bound || _steps != _recording.steps) {
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, fitting->_pipeline);
        _arguments.rewrite();
    }
    _bound = fitting;
    _steps = _recording.steps;
    order(used, asked.indirect, indirect);
    _recording.recordBarrier();

    if (used.readsGrid && memcmp(asked.threadsPerGrid, _grid.threads, sizeof _grid.threads)) {
        memcpy(_grid.threads, asked.threadsPerGrid, sizeof _grid.threads);
        _arguments.rewrite();
    }
    const uint32_t declared = (_bound->_threadgroupBytes + 15) & ~15u;
    const bool copiesRegion = used.readsGrid && _region;
    if (_arguments.changed() || copiesRegion) {
        const KernelArguments kernel = {_grid, _threadgroupBytes, declared};
        const uint64_t written = _arguments->write(_recording.upkeep, _bound->_kernel, &kernel, nullptr);
        if (copiesRegion) copyRegion(written + used.gridOffset() + offsetof(shader::Grid, region));
        push(shader::recordAddressOffset(shader::Stage::Compute), written);
        _arguments.written();
    }
    adreno::Dispatch dispatch = asked;
    dispatch.threadgroupBytes = declared;
    forEachBit(used.threadgroupBuffers, [&](unsigned i) { dispatch.threadgroupBytes += (_threadgroupBytes[i] + 15) & ~15u; });
    adreno::dispatch(commands, dispatch);
}

void Dispatches::dispatchThreadgroups(MTLSize threadgroups, MTLSize threads) {
    dispatch({
        .threadsPerThreadgroup = {uint32_t(threads.width), uint32_t(threads.height), uint32_t(threads.depth)},
        .threadgroups = {uint32_t(threadgroups.width), uint32_t(threadgroups.height), uint32_t(threadgroups.depth)},
    }, nil);
}
void Dispatches::dispatchThreads(MTLSize grid, MTLSize threads) {
    if (grid.width % threads.width == 0 && grid.height % threads.height == 0 && grid.depth % threads.depth == 0)
        return dispatchThreadgroups({grid.width / threads.width, grid.height / threads.height, grid.depth / threads.depth}, threads);
    dispatch({
        .threadsPerThreadgroup = {uint32_t(threads.width), uint32_t(threads.height), uint32_t(threads.depth)},
        .threadsPerGrid = {uint32_t(grid.width), uint32_t(grid.height), uint32_t(grid.depth)},
    }, nil);
}
void Dispatches::dispatchIndirect(uint64_t threadgroups, AdrenoMemory *memory, MTLSize threads) {
    dispatch({
        .threadsPerThreadgroup = {uint32_t(threads.width), uint32_t(threads.height), uint32_t(threads.depth)},
        .indirect = threadgroups,
    }, memory);
}

// ---- dispatches from memory

// What they find of the encoder's: its arguments, as far as KERNEL uses them.
void Dispatches::bindForCommands(const StageInterface &kernel, bool inheritsPipeline) {
    if (inheritsPipeline) push(shader::recordAddressOffset(shader::Stage::Compute), _arguments->write(_recording.upkeep, kernel, nullptr, nullptr));
    push(shader::bufferTableOffset(shader::Stage::Compute), _arguments->writeBuffers(_recording.upkeep, kernel.arguments));
    _bound = nil;                                      // the push constants are not a dispatch's either
}

// The command processor cannot divide a grid into threadgroups, so the GPU first writes a command from the arguments.
void Dispatches::dispatchThreadsIndirect(uint64_t arguments) {
    if (!_pipeline) return _recording.fail(@"a dispatch without a compute pipeline");
    AdrenoComputePipeline *fitting = [_pipeline pipelineForCodedTextures:_arguments->coded(_pipeline->_kernel.arguments) in:_recording];
    if (!(fitting = [fitting pipelineForCommandsIn:_recording])) return;

    constexpr shader::Commands layout = shader::DispatchCommand::layout(1, true, 0, std::extent_v<decltype(_threadgroupBytes)>);
    alignas(shader::Commands) char written[sizeof layout + layout.stride];
    const Slice memory = _recording.upkeep.allocate(sizeof written), step = _recording.upkeep.allocate(sizeof(adreno::WrittenDispatch));
    const uint64_t at = memory.address + sizeof layout;
    adreno::clear(layout, written, memory.address);
    auto &command = *reinterpret_cast<shader::DispatchCommand *>(written + sizeof layout);
    command.grid.region = _grid.region;
    command.grid.pipeline = fitting->_forCommands->memory;               // which is bound already, but for the threadgroup memory
    forEachBit(fitting->_kernel.arguments.threadgroupBuffers, [&](unsigned i) { adreno::setThreadgroupMemory(command, i, _threadgroupBytes[i]); });
    memcpy(memory.contents, written, sizeof written);
    *static_cast<adreno::WrittenDispatch *>(step.contents) = {arguments, at};

    StageInterface kernel = fitting->_kernel;
    kernel.arguments = kernel.arguments.ofCommands();
    refreshCopies(kernel.arguments);
    order(kernel.arguments, false, nil);
    _recording.step(adreno::Step::WriteDispatch, step.address, 1, 1);
    VkCommandBuffer commands = _recording.commands();
    Barrier barrier;
    barrier.add(bit(UnitCompute), bit(UnitCommand) | bit(UnitCompute));
    record(commands, barrier);
    if (_region) copyRegion(at + offsetof(shader::DispatchCommand, grid.region));
    bindForCommands(kernel, true);
    adreno::dispatch(commands, {memory.address, layout.stride, 0, 1}, fitting->_forCommands);
}

// Everything the dispatches of COMMANDS need besides themselves, and the encoder's PIPELINE when they inherit it; false when it is none of
// theirs. RANGE has their range.
bool Dispatches::prepareToExecute(AdrenoIndirectCommands *commands, AdrenoMemory *range, const shader::KernelPipeline **pipeline) {
    // A pipeline that a command brings may use any buffer of the encoder's.
    StageInterface kernel = {{.buffers = 0x7fffffff, .writtenBuffers = 0x7fffffff, .buffersApart = 1}};
    *pipeline = nullptr;
    if (commands->_inheritsPipeline) {
        AdrenoComputePipeline *fitting = [_pipeline pipelineForCodedTextures:_arguments->coded(_pipeline->_kernel.arguments) in:_recording];
        if (!fitting) return false;
        if (!(*pipeline = fitting->_forCommands)) {
            _recording.fail(@"a compute pipeline without supportIndirectCommandBuffers for an indirect command buffer");
            return false;
        }
        kernel = fitting->_kernel;
        kernel.arguments = kernel.arguments.ofCommands();
    }
    if (commands->_layout.kernelTable) kernel.arguments.buffers = kernel.arguments.writtenBuffers = 0;         // the commands have them
    refreshCopies(kernel.arguments);
    order(kernel.arguments, true, range);
    _recording.upkeep.retain(commands);
    _recording.hazards.access(commands->_memory, bit(UnitCommand) | bit(UnitCompute), 0);
    _recording.recordBarrier();
    bindForCommands(kernel, *pipeline);
    return true;
}
bool Dispatches::execute(AdrenoIndirectCommands *commands, NSRange range) {
    if (![commands dispatches:range] || (commands->_inheritsPipeline && !_pipeline)) return false;
    const adreno::CommandRange some = {commands->_buffer->_address, commands->_layout.stride, uint32_t(range.location), uint32_t(range.length)};
    const shader::KernelPipeline *pipeline;
    if (range.length && prepareToExecute(commands, nil, &pipeline)) adreno::dispatch(_recording.commands(), some, pipeline);
    return true;
}
bool Dispatches::execute(AdrenoIndirectCommands *commands, uint64_t range, AdrenoMemory *memory) {
    const NSRange all = NSMakeRange(0, commands.size);
    if (![commands dispatches:all] || (commands->_inheritsPipeline && !_pipeline) || commands.bytes > adreno::mostCommandBytes) return false;
    const shader::KernelPipeline *pipeline;
    if (!prepareToExecute(commands, memory, &pipeline)) return true;
    const Slice scratch = _recording.upkeep.allocate(adreno::rangeScratchBytes);
    memset(scratch.contents, 0, adreno::rangeScratchBytes);
    adreno::dispatch(_recording.commands(),
                     {commands->_buffer->_address, commands->_layout.stride, range, {scratch.contents, scratch.address}}, pipeline);
    return true;
}

// ---- order

void Dispatches::use(AdrenoMemory *memory, bool written) {
    Access &access = _indirect[memory];
    access.reads = bit(UnitCompute);
    if (written) access.writes = bit(UnitCompute);
}
void Dispatches::wait(Units units, Units work) {
    _recording.hazards.beginScope();
    _recording.hazards.wait(units, work);
}
