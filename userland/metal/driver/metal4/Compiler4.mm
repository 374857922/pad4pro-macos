// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "Compiler4.h"
#import "../Pipeline.h"

#include <algorithm>

namespace {

id _Nullable fail(NSError **error, NSString *text) {
    if (error) *error = driverError(text);
    return nil;
}

// ---- functions

id<MTLFunction> stitchedFunction(MTL4StitchedFunctionDescriptor *descriptor, id<MTLDevice> device, NSError **error);

// Specialized with CONSTANTS and called NAME then, unless they are null.
id<MTLFunction> functionOf(MTL4FunctionDescriptor *descriptor, MTLFunctionConstantValues *constants, NSString *name, id<MTLDevice> device,
                           NSError **error) {
    if ([descriptor isKindOfClass:MTL4SpecializedFunctionDescriptor.class]) {
        auto *one = (MTL4SpecializedFunctionDescriptor *)descriptor;
        return functionOf(one.functionDescriptor, one.constantValues, one.specializedName, device, error);
    }
    if ([descriptor isKindOfClass:MTL4StitchedFunctionDescriptor.class] && !constants)
        return stitchedFunction((MTL4StitchedFunctionDescriptor *)descriptor, device, error);
    if (![descriptor isKindOfClass:MTL4LibraryFunctionDescriptor.class]) return fail(error, @"a function descriptor of an unknown kind");
    auto *one = (MTL4LibraryFunctionDescriptor *)descriptor;
    MTLFunctionDescriptor *wanted = [MTLFunctionDescriptor functionDescriptor];
    wanted.name = one.name;
    wanted.constantValues = constants;
    wanted.specializedName = name;
    id<MTLFunction> function = [one.library newFunctionWithDescriptor:wanted error:error];
    if (!function && error && !*error) fail(error, [NSString stringWithFormat:@"the library has no function %@", one.name]);
    return function;
}

NSArray<id<MTLFunction>> *functionsOf(NSArray<MTL4FunctionDescriptor *> *descriptors, id<MTLDevice> device, NSError **error) {
    NSMutableArray<id<MTLFunction>> *functions = [NSMutableArray array];
    for (MTL4FunctionDescriptor *one in descriptors) {
        id<MTLFunction> function = functionOf(one, nil, nil, device, error);
        if (!function) return nil;
        [functions addObject:function];
    }
    return functions;
}

id<MTLFunction> stitchedFunction(MTL4StitchedFunctionDescriptor *descriptor, id<MTLDevice> device, NSError **error) {
    MTLStitchedLibraryDescriptor *wanted = [MTLStitchedLibraryDescriptor new];
    wanted.functions = functionsOf(descriptor.functionDescriptors, device, error);
    if (!wanted.functions) return nil;
    wanted.functionGraphs = @[descriptor.functionGraph];
    return [[device newLibraryWithStitchedDescriptor:wanted error:error] newFunctionWithName:descriptor.functionGraph.functionName];
}

// Null, without an error, for a function that calls no others.
MTLLinkedFunctions *linkedFunctions(MTL4StaticLinkingDescriptor *descriptor, id<MTLDevice> device, NSError **error) {
    if (!descriptor.functionDescriptors.count && !descriptor.privateFunctionDescriptors.count) return nil;
    MTLLinkedFunctions *linked = [MTLLinkedFunctions linkedFunctions];
    if (!(linked.functions = functionsOf(descriptor.functionDescriptors, device, error))) return nil;
    if (!(linked.privateFunctions = functionsOf(descriptor.privateFunctionDescriptors, device, error))) return nil;
    NSMutableDictionary<NSString *, NSArray<id<MTLFunction>> *> *groups = [NSMutableDictionary dictionary];
    for (NSString *name in descriptor.groups)
        if (!(groups[name] = functionsOf(descriptor.groups[name], device, error))) return nil;
    linked.groups = groups;
    return linked;
}

bool linksMore(MTL4PipelineStageDynamicLinkingDescriptor *descriptor) {
    return descriptor.binaryLinkedFunctions.count || descriptor.preloadedLibraries.count;
}

// ---- pipelines

MTLPipelineOption reflectionOf(MTL4PipelineOptions *options) {
    static_assert(MTLPipelineOptionBindingInfo == int(MTL4ShaderReflectionBindingInfo) &&
                  MTLPipelineOptionBufferTypeInfo == int(MTL4ShaderReflectionBufferTypeInfo));
    return MTLPipelineOption(options.shaderReflection);
}

bool isUnspecialized(MTL4RenderPipelineColorAttachmentDescriptor *one) {
    return one.pixelFormat == MTLPixelFormatUnspecialized || one.blendingState == MTL4BlendStateUnspecialized ||
           one.writeMask == MTLColorWriteMaskUnspecialized || one.rgbBlendOperation == MTLBlendOperationUnspecialized ||
           one.alphaBlendOperation == MTLBlendOperationUnspecialized || one.sourceRGBBlendFactor == MTLBlendFactorUnspecialized ||
           one.destinationRGBBlendFactor == MTLBlendFactorUnspecialized || one.sourceAlphaBlendFactor == MTLBlendFactorUnspecialized ||
           one.destinationAlphaBlendFactor == MTLBlendFactorUnspecialized;
}
bool isUnspecialized(MTL4RenderPipelineDescriptor *descriptor) {
    for (unsigned i = 0; i < 8; i++)
        if (isUnspecialized(descriptor.colorAttachments[i])) return true;
    return false;
}

void describeAttachment(MTL4RenderPipelineColorAttachmentDescriptor *from, MTLRenderPipelineColorAttachmentDescriptor *to) {
    if (isUnspecialized(from)) return;                 // nothing draws with the pipeline before it is specialized
    to.pixelFormat = from.pixelFormat;
    to.writeMask = from.writeMask;
    to.blendingEnabled = from.blendingState == MTL4BlendStateEnabled;
    to.sourceRGBBlendFactor = from.sourceRGBBlendFactor;
    to.destinationRGBBlendFactor = from.destinationRGBBlendFactor;
    to.rgbBlendOperation = from.rgbBlendOperation;
    to.sourceAlphaBlendFactor = from.sourceAlphaBlendFactor;
    to.destinationAlphaBlendFactor = from.destinationAlphaBlendFactor;
    to.alphaBlendOperation = from.alphaBlendOperation;
}

}  // namespace

@implementation AdrenoCompiler4 {
    AdrenoDevice *__unsafe_unretained _device;
    dispatch_queue_t _tasks;
}

- (instancetype)initWithDevice:(AdrenoDevice *)device descriptor:(MTL4CompilerDescriptor *)descriptor {
    if (!(self = [super initWithDevice:device descriptor:descriptor])) return nil;
    _device = device;
    dispatch_queue_attr_t concurrent = dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_CONCURRENT, QOS_CLASS_USER_INITIATED, 0);
    _tasks = dispatch_queue_create("Metal compiler tasks", concurrent);
    return self;
}
- (void)cancel {}

- (id<MTL4CompilerTask>)start:(void (^)(void))compile {
    _MTL4DispatchBlockCompilerTask *task = [[_MTL4DispatchBlockCompilerTask alloc] initWithCompiler:self];
    __weak _MTL4DispatchBlockCompilerTask *running = task;              // which has the block
    dispatch_block_t block = dispatch_block_create(dispatch_block_flags_t(0), ^{
        [running setStatus:MTL4CompilerTaskStatusCompiling];
        compile();
        [running setStatus:MTL4CompilerTaskStatusFinished];
        [running setHasNoPendingCompletionHandlers];
    });
    [task setStatus:MTL4CompilerTaskStatusScheduled];
    [task setBlock:block];
    dispatch_async(_tasks, block);
    return task;
}

// ---- render pipelines

- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTL4PipelineDescriptor *)descriptor
                                                compilerTaskOptions:(MTL4CompilerTaskOptions *)options
                                                              error:(NSError **)error {
    if (![descriptor isKindOfClass:MTL4RenderPipelineDescriptor.class]) return fail(error, @"mesh and tile pipelines are not supported");
    auto *from = (MTL4RenderPipelineDescriptor *)descriptor;
    if (from.colorAttachmentMappingState != MTL4LogicalToPhysicalColorAttachmentMappingStateIdentity)
        return fail(error, @"a map of colour attachments is not supported");
    MTL4FunctionDescriptor *fragmentFrom = from.fragmentFunctionDescriptor;
    NSError *problem = nil;
    id<MTLFunction> vertex = functionOf(from.vertexFunctionDescriptor, nil, nil, _device, &problem);
    id<MTLFunction> fragment = fragmentFrom && !problem ? functionOf(fragmentFrom, nil, nil, _device, &problem) : nil;
    MTLLinkedFunctions *vertexLinks = problem ? nil : linkedFunctions(from.vertexStaticLinkingDescriptor, _device, &problem);
    MTLLinkedFunctions *fragmentLinks = problem ? nil : linkedFunctions(from.fragmentStaticLinkingDescriptor, _device, &problem);
    if (problem) {
        if (error) *error = problem;
        return nil;
    }
    MTLRenderPipelineDescriptor *to = [MTLRenderPipelineDescriptor new];
    if (from.label) to.label = from.label;
    to.vertexFunction = vertex;
    to.fragmentFunction = fragment;
    to.vertexLinkedFunctions = vertexLinks;
    to.fragmentLinkedFunctions = fragmentLinks;
    to.vertexDescriptor = from.vertexDescriptor;
    to.rasterSampleCount = std::max<NSUInteger>(from.rasterSampleCount, 1);
    to.alphaToCoverageEnabled = from.alphaToCoverageState == MTL4AlphaToCoverageStateEnabled;
    to.alphaToOneEnabled = from.alphaToOneState == MTL4AlphaToOneStateEnabled;
    to.rasterizationEnabled = from.rasterizationEnabled;
    to.maxVertexAmplificationCount = std::max<NSUInteger>(from.maxVertexAmplificationCount, 1);
    to.inputPrimitiveTopology = from.inputPrimitiveTopology;
    to.supportIndirectCommandBuffers = from.supportIndirectCommandBuffers == MTL4IndirectCommandBufferSupportStateEnabled;
    to.shaderValidation = from.options.shaderValidation;
    for (unsigned i = 0; i < 8; i++) describeAttachment(from.colorAttachments[i], to.colorAttachments[i]);
    // Metal 4 leaves these to the pass, and so does the GPU: only a pipeline that never has any does without its fragment function.
    to.depthAttachmentPixelFormat = to.stencilAttachmentPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
    MTLRenderPipelineReflection *reflection = nil;
    AdrenoRenderPipeline *made = (id)[_device newRenderPipelineStateWithDescriptor:to options:reflectionOf(from.options) reflection:&reflection
                                                                             error:error];
    if (made && isUnspecialized(from)) made->_unspecialized = [from copy];
    if (made && from.options.shaderReflection) made->_reflection = reflection;
    return made;
}
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTL4PipelineDescriptor *)descriptor
                                           dynamicLinkingDescriptor:(MTL4RenderPipelineDynamicLinkingDescriptor *)linking
                                                compilerTaskOptions:(MTL4CompilerTaskOptions *)options
                                                              error:(NSError **)error {
    if (linksMore(linking.vertexLinkingDescriptor) || linksMore(linking.fragmentLinkingDescriptor))
        return fail(error, @"functions and libraries linked at run time are not supported");
    return [self newRenderPipelineStateWithDescriptor:descriptor compilerTaskOptions:options error:error];
}
- (id<MTLRenderPipelineState>)newRenderPipelineStateBySpecializationWithDescriptor:(MTL4PipelineDescriptor *)descriptor
                                                                          pipeline:(id<MTLRenderPipelineState>)pipeline
                                                                             error:(NSError **)error {
    MTL4RenderPipelineDescriptor *whole = [((AdrenoRenderPipeline *)pipeline)->_unspecialized copy];
    if (!whole || ![descriptor isKindOfClass:MTL4RenderPipelineDescriptor.class]) return fail(error, @"the pipeline has nothing to specialize");
    for (unsigned i = 0; i < 8; i++) whole.colorAttachments[i] = ((MTL4RenderPipelineDescriptor *)descriptor).colorAttachments[i];
    return [self newRenderPipelineStateWithDescriptor:whole compilerTaskOptions:nil error:error];
}

- (id<MTL4CompilerTask>)newRenderPipelineStateWithDescriptor:(MTL4PipelineDescriptor *)descriptor
                                         compilerTaskOptions:(MTL4CompilerTaskOptions *)options
                                           completionHandler:(MTLNewRenderPipelineStateCompletionHandler)handler {
    return [self newRenderPipelineStateWithDescriptor:descriptor dynamicLinkingDescriptor:nil compilerTaskOptions:options completionHandler:handler];
}
- (id<MTL4CompilerTask>)newRenderPipelineStateWithDescriptor:(MTL4PipelineDescriptor *)descriptor
                                    dynamicLinkingDescriptor:(MTL4RenderPipelineDynamicLinkingDescriptor *)linking
                                         compilerTaskOptions:(MTL4CompilerTaskOptions *)options
                                           completionHandler:(MTLNewRenderPipelineStateCompletionHandler)handler {
    descriptor = [descriptor copy];
    linking = [linking copy];
    return [self start:^{
        NSError *error = nil;
        id<MTLRenderPipelineState> pipeline = [self newRenderPipelineStateWithDescriptor:descriptor dynamicLinkingDescriptor:linking
                                                                     compilerTaskOptions:options error:&error];
        handler(pipeline, error);
    }];
}
- (id<MTL4CompilerTask>)newRenderPipelineStateBySpecializationWithDescriptor:(MTL4PipelineDescriptor *)descriptor
                                                                    pipeline:(id<MTLRenderPipelineState>)pipeline
                                                           completionHandler:(MTLNewRenderPipelineStateCompletionHandler)handler {
    descriptor = [descriptor copy];
    return [self start:^{
        NSError *error = nil;
        id<MTLRenderPipelineState> made = [self newRenderPipelineStateBySpecializationWithDescriptor:descriptor pipeline:pipeline error:&error];
        handler(made, error);
    }];
}

// ---- compute pipelines

- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTL4ComputePipelineDescriptor *)from
                                                 compilerTaskOptions:(MTL4CompilerTaskOptions *)options
                                                               error:(NSError **)error {
    NSError *problem = nil;
    id<MTLFunction> kernel = functionOf(from.computeFunctionDescriptor, nil, nil, _device, &problem);
    MTLLinkedFunctions *links = problem ? nil : linkedFunctions(from.staticLinkingDescriptor, _device, &problem);
    if (problem) {
        if (error) *error = problem;
        return nil;
    }
    MTLComputePipelineDescriptor *to = [MTLComputePipelineDescriptor new];
    if (from.label) to.label = from.label;
    to.computeFunction = kernel;
    to.linkedFunctions = links;
    to.threadGroupSizeIsMultipleOfThreadExecutionWidth = from.threadGroupSizeIsMultipleOfThreadExecutionWidth;
    to.maxTotalThreadsPerThreadgroup = from.maxTotalThreadsPerThreadgroup;
    to.requiredThreadsPerThreadgroup = from.requiredThreadsPerThreadgroup;
    to.supportIndirectCommandBuffers = from.supportIndirectCommandBuffers == MTL4IndirectCommandBufferSupportStateEnabled;
    to.shaderValidation = from.options.shaderValidation;
    MTLComputePipelineReflection *reflection = nil;
    AdrenoComputePipeline *made = (id)[_device newComputePipelineStateWithDescriptor:to options:reflectionOf(from.options) reflection:&reflection
                                                                               error:error];
    if (made && from.options.shaderReflection) made->_reflection = reflection;
    return made;
}
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTL4ComputePipelineDescriptor *)descriptor
                                            dynamicLinkingDescriptor:(MTL4PipelineStageDynamicLinkingDescriptor *)linking
                                                 compilerTaskOptions:(MTL4CompilerTaskOptions *)options
                                                               error:(NSError **)error {
    if (linksMore(linking)) return fail(error, @"functions and libraries linked at run time are not supported");
    return [self newComputePipelineStateWithDescriptor:descriptor compilerTaskOptions:options error:error];
}
- (id<MTL4CompilerTask>)newComputePipelineStateWithDescriptor:(MTL4ComputePipelineDescriptor *)descriptor
                                          compilerTaskOptions:(MTL4CompilerTaskOptions *)options
                                            completionHandler:(MTLNewComputePipelineStateCompletionHandler)handler {
    return [self newComputePipelineStateWithDescriptor:descriptor dynamicLinkingDescriptor:nil compilerTaskOptions:options completionHandler:handler];
}
- (id<MTL4CompilerTask>)newComputePipelineStateWithDescriptor:(MTL4ComputePipelineDescriptor *)descriptor
                                     dynamicLinkingDescriptor:(MTL4PipelineStageDynamicLinkingDescriptor *)linking
                                          compilerTaskOptions:(MTL4CompilerTaskOptions *)options
                                            completionHandler:(MTLNewComputePipelineStateCompletionHandler)handler {
    descriptor = [descriptor copy];
    linking = [linking copy];
    return [self start:^{
        NSError *error = nil;
        id<MTLComputePipelineState> pipeline = [self newComputePipelineStateWithDescriptor:descriptor dynamicLinkingDescriptor:linking
                                                                      compilerTaskOptions:options error:&error];
        handler(pipeline, error);
    }];
}

// ---- what would be called through a pointer, which this GPU's functions cannot be

- (id<MTLDynamicLibrary>)newDynamicLibrary:(id<MTLLibrary>)library error:(NSError **)error {
    return fail(error, @"dynamic libraries are not supported");
}
- (id<MTL4CompilerTask>)newDynamicLibrary:(id<MTLLibrary>)library completionHandler:(MTLNewDynamicLibraryCompletionHandler)handler {
    return [self start:^{ handler(nil, driverError(@"dynamic libraries are not supported")); }];
}
- (id<MTL4BinaryFunction>)newBinaryFunctionWithDescriptor:(MTL4BinaryFunctionDescriptor *)descriptor
                                      compilerTaskOptions:(MTL4CompilerTaskOptions *)options
                                                    error:(NSError **)error {
    return fail(error, @"binary functions are not supported");
}
- (id<MTL4CompilerTask>)newBinaryFunctionWithDescriptor:(MTL4BinaryFunctionDescriptor *)descriptor
                                    compilerTaskOptions:(MTL4CompilerTaskOptions *)options
                                      completionHandler:(MTL4NewBinaryFunctionCompletionHandler)handler {
    return [self start:^{ handler(nil, driverError(@"binary functions are not supported")); }];
}
- (id<MTL4BinaryFunction>)newBinaryFunctionWithDescriptor:(MTL4BinaryFunctionDescriptor *)descriptor
                                             functionType:(MTLFunctionType)type
                                      compilerTaskOptions:(MTL4CompilerTaskOptions *)options
                                                    error:(NSError **)error {
    return [self newBinaryFunctionWithDescriptor:descriptor compilerTaskOptions:options error:error];
}
- (id<MTL4CompilerTask>)newBinaryFunctionWithDescriptor:(MTL4BinaryFunctionDescriptor *)descriptor
                                           functionType:(MTLFunctionType)type
                                    compilerTaskOptions:(MTL4CompilerTaskOptions *)options
                                      completionHandler:(MTL4NewBinaryFunctionCompletionHandler)handler {
    return [self newBinaryFunctionWithDescriptor:descriptor compilerTaskOptions:options completionHandler:handler];
}

@end
