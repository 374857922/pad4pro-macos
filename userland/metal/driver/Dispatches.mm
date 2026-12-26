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
    _arguments.rewrite();
}

// Brings a copy up to date, once: nothing but a dispatch of this encoder that has the rows as a buffer could change them after that.
void Dispatches::refresh(AdrenoTexture *texture, bool written) {
    if (!_copies.add(texture, written)) return;
    [texture refreshIn:_recording];
    _recording.hazards.beginScope();
}

void Dispatches::push(uint32_t offset, uint64_t address) {
    vkCmdPushConstants(_recording.commands(), _recording.device->_gpu->layout, VK_SHADER_STAGE_ALL, offset, sizeof address, &address);
}

// Puts a dispatch that has USED of the arguments, and reads INDIRECT before that, after everything it depends on.
void Dispatches::order(const shader::Arguments &used, AdrenoMemory *indirect) {
    Hazards &hazards = _recording.hazards;
    if (_serial) hazards.beginScope();
    _arguments->forEachMemory(used, [&](AdrenoMemory *__unsafe_unretained memory, bool written) {
        hazards.access(memory, bit(UnitCompute), written ? bit(UnitCompute) : 0);
    });
    hazards.access(_indirect);
    if (indirect) hazards.access(indirect, bit(UnitCommand), 0);
}

void Dispatches::dispatch(const adreno::Dispatch &asked, AdrenoMemory *indirect) {
    if (!_pipeline) return _recording.fail(@"a dispatch without a compute pipeline");
    if (_arguments.changed()) _coded = [_pipeline pipelineForCodedTextures:_arguments->coded(_pipeline->_kernel.arguments) in:_recording];
    const uint32_t *size = asked.threadsPerThreadgroup;
    AdrenoComputePipeline *fitting = [_coded pipelineForThreadgroup:MTLSizeMake(size[0], size[1], size[2]) in:_recording];
    if (!fitting) return;
    const shader::Arguments &used = fitting->_kernel.arguments;
    VkCommandBuffer commands = _recording.commands();

    _arguments->forEachCopy(used, [&](AdrenoTexture *__unsafe_unretained texture, bool written) { refresh(texture, written); });
    if (fitting != _bound || _steps != _recording.steps) {
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, fitting->_pipeline);
        _arguments.rewrite();
    }
    _bound = fitting;
    _steps = _recording.steps;
    order(used, indirect);
    if (asked.indirect) _recording.hazards.readArguments();
    _recording.recordBarrier();

    if (used.readsGrid && memcmp(asked.threadsPerGrid, _grid.threads, sizeof _grid.threads)) {
        memcpy(_grid.threads, asked.threadsPerGrid, sizeof _grid.threads);
        _arguments.rewrite();
    }
    const uint32_t declared = (_bound->_threadgroupBytes + 15) & ~15u;
    if (_arguments.changed()) {
        const KernelArguments kernel = {_grid, _threadgroupBytes, declared};
        push(shader::recordAddressOffset(shader::Stage::Compute), _arguments->write(_recording.upkeep, _bound->_kernel, &kernel, nullptr));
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

// ---- commands from indirect command buffers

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
    _arguments->forEachCopy(kernel.arguments, [&](AdrenoTexture *__unsafe_unretained texture, bool written) { refresh(texture, written); });
    order(kernel.arguments, range);
    _recording.hazards.readArguments();
    _recording.upkeep.retain(commands);
    _recording.hazards.access(commands->_memory, bit(UnitCommand) | bit(UnitCompute), 0);
    _recording.recordBarrier();
    if (*pipeline) push(shader::recordAddressOffset(shader::Stage::Compute), _arguments->write(_recording.upkeep, kernel, nullptr, nullptr));
    push(shader::bufferTableOffset(shader::Stage::Compute), _arguments->writeBuffers(_recording.upkeep, kernel.arguments));
    _bound = nil;                                      // the push constants are not a dispatch's either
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
