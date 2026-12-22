//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/ShaderResources.h"
#include "Metal/AuxiliaryAttachment.h"
#import <objc/message.h>
#import <TargetConditionals.h>
#import "Metal/NSBundle+IPRModule.h"
#include "Metal/Shaders/ShaderTypes.h"

namespace ipr::metal {

ShaderResources::ShaderResources(id<MTLDevice> device) : device_(device) {
    NSError *error = nil;
    library_ = [device newDefaultLibraryWithBundle:[NSBundle ipr_moduleBundle] error:&error];
    if (!library_) {
        IPR_REPORT_ERROR("ShaderResources", "failed to load the Metal library: ", description(error));
        return;
    }
    MTLSamplerDescriptor *samplerDescriptor = [[MTLSamplerDescriptor alloc] init];
    samplerDescriptor.minFilter = MTLSamplerMinMagFilterLinear;
    samplerDescriptor.magFilter = MTLSamplerMinMagFilterLinear;
    samplerDescriptor.sAddressMode = MTLSamplerAddressModeClampToEdge;
    samplerDescriptor.tAddressMode = MTLSamplerAddressModeClampToEdge;
    linearSampler_ = [device newSamplerStateWithDescriptor:samplerDescriptor];
    samplerDescriptor.sAddressMode = MTLSamplerAddressModeClampToZero;
    samplerDescriptor.tAddressMode = MTLSamplerAddressModeClampToZero;
    clampToZeroSampler_ = [device newSamplerStateWithDescriptor:samplerDescriptor];
    samplerDescriptor.sAddressMode = MTLSamplerAddressModeClampToEdge;
    samplerDescriptor.tAddressMode = MTLSamplerAddressModeClampToEdge;
    samplerDescriptor.mipFilter = MTLSamplerMipFilterLinear;
    mipmapSampler_ = [device newSamplerStateWithDescriptor:samplerDescriptor];
    for (size_t index = 0; index < 8; ++index) {
        samplerDescriptor.minFilter = index & 1 ? MTLSamplerMinMagFilterNearest : MTLSamplerMinMagFilterLinear;
        samplerDescriptor.magFilter = index & 2 ? MTLSamplerMinMagFilterNearest : MTLSamplerMinMagFilterLinear;
        samplerDescriptor.mipFilter = index & 4 ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNotMipmapped;
        contentSamplers_[index] = [device newSamplerStateWithDescriptor:samplerDescriptor];
    }
    // NDC y = -1 (bottom) maps to v = 1 (bottom row): texture space is y-down.
    const ipr::shader::FullScreenVertex vertices[4] = {
        {{-1.0f, -1.0f}, {0.0f, 1.0f}},
        {{ 1.0f, -1.0f}, {1.0f, 1.0f}},
        {{-1.0f,  1.0f}, {0.0f, 0.0f}},
        {{ 1.0f,  1.0f}, {1.0f, 0.0f}},
    };
    fullScreenQuadBuffer_ = [device newBufferWithBytes:vertices length:sizeof(vertices) options:MTLResourceStorageModeShared];
    using namespace shaderFunction;
    for (NSString *kernel :
         {pathFieldKernel,
          atlasRegionFillKernel,
          variableBlurCopyKernel,
          variableBlurMirrorCopyKernel,
          variableBlurDownsampleKernel}) {
        computePipeline(kernel);
    }
    for (NSString *fragment :
         {glassBackgroundTextureFragment,
          glassBackgroundSDFFragment,
          glassForegroundTextureFragment,
          glassForegroundSDFFragment,
          displacementMapFragment,
          projectColorFragment,
          variableBlurFragment,
          usesHalfPrecisionShaders() ? colorMatrixHalfFragment : colorMatrixFragment,
          opacityPairFragment,
          alphaThresholdFragment,
          alphaSmoothThresholdFragment,
          vibrantColorMatrixFragment,
          luminanceCurveMapFragment,
          luminanceColorMapFragment,
          chromaticAberrationFragment}) {
        // The intermediate formats of an 8-bit destination and of an unknown or 16-bit one
        // (`ipr::intermediatePixelFormat`); an extended-range destination's RGBA16Float pipelines
        // are made on first use.
        for (const auto format : {MTLPixelFormatBGRA8Unorm, MTLPixelFormatRGBA16Unorm}) {
            fullScreenPipeline(fragment, format);
        }
    }
    fullScreenPipeline(sdfGlassDisplacementFragment, MTLPixelFormatRGBA16Float);
    fullScreenPipeline(sdfVisualizationFragment, MTLPixelFormatRGBA16Unorm);
    if ([device_ supportsFamily:MTLGPUFamilyApple2]) {
        for (const auto format : {MTLPixelFormatBGRA8Unorm, MTLPixelFormatRGBA16Unorm, MTLPixelFormatRGBA16Float}) {
            fullScreenPipeline(vibrantColorMatrixCompositeFragment, format);
        }
    }

}

id<MTLTexture> ShaderResources::placeholderTexture() {
    if (!placeholderTexture_ && device_) {
        MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                              width:1
                                                                                             height:1
                                                                                          mipmapped:NO];
        descriptor.usage = MTLTextureUsageShaderRead;
        descriptor.storageMode = MTLStorageModeShared;
        placeholderTexture_ = [device_ newTextureWithDescriptor:descriptor];
        const uint8_t clear[4] = {0, 0, 0, 0};
        [placeholderTexture_ replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:clear bytesPerRow:4];
    }
    return placeholderTexture_;
}

id<MTLFunction> ShaderResources::function(NSString *name) {
    if (!library_) {
        return nil;
    }
    const std::string key = name.UTF8String;
    const auto cached = functions_.find(key);
    if (cached != functions_.end()) {
        return cached->second;
    }
    id<MTLFunction> function = [library_ newFunctionWithName:name];
    if (!function) {
        IPR_REPORT_ERROR("ShaderResources", "missing shader function ", key);
    }
    functions_[key] = function;
    return function;
}

id<MTLRenderPipelineState> ShaderResources::fullScreenPipeline(NSString *fragmentFunction, MTLPixelFormat pixelFormat) {
    #if TARGET_OS_SIMULATOR
    // Simulator GPUs can report an Apple family without supporting framebuffer fetch.
    // A missing composite pipeline selects the existing texture-based filter pass.
    if ([fragmentFunction isEqualToString:shaderFunction::vibrantColorMatrixCompositeFragment]) {
        return nil;
    }
    #endif
    const void *name = (__bridge const void *)fragmentFunction;
    for (const auto &entry : fastFullScreenPipelines_) {
        if (entry.name == name && entry.format == pixelFormat) {
            return entry.pipeline;
        }
    }
    const std::string key = std::string(fragmentFunction.UTF8String) + "/" + std::to_string(pixelFormat);
    const auto cached = fullScreenPipelines_.find(key);
    if (cached != fullScreenPipelines_.end()) {
        if (fastFullScreenPipelines_.size() < 256) {
            fastFullScreenPipelines_.push_back({name, pixelFormat, cached->second});
        }
        return cached->second;
    }
    __strong id<MTLRenderPipelineState> &pipeline = fullScreenPipelines_[key];
    id<MTLFunction> vertex = function(shaderFunction::fullScreenVertex);
    id<MTLFunction> fragment = function(fragmentFunction);
    if (!vertex || !fragment) {
        return nil;
    }
    MTLRenderPipelineDescriptor *descriptor = [[MTLRenderPipelineDescriptor alloc] init];
    descriptor.vertexFunction = vertex;
    descriptor.fragmentFunction = fragment;
    descriptor.colorAttachments[0].pixelFormat = pixelFormat;
    descriptor.colorAttachments[0].blendingEnabled = NO;
    descriptor.label = fragmentFunction;
    declareAuxiliaryAttachment(descriptor, device_);
    NSError *error = nil;
    pipeline = [device_ newRenderPipelineStateWithDescriptor:descriptor error:&error];
    if (!pipeline) {
        IPR_REPORT_ERROR("ShaderResources", "pipeline ", key, " failed: ", description(error));
    }
    return pipeline;
}

id<MTLRenderPipelineState> ShaderResources::renderPipeline(const std::string &key, MTLRenderPipelineDescriptor *descriptor) {
    const auto cached = renderPipelines_.find(key);
    if (cached != renderPipelines_.end()) {
        return cached->second;
    }
    __strong id<MTLRenderPipelineState> &pipeline = renderPipelines_[key];
    if (!descriptor.vertexFunction || !descriptor.fragmentFunction) {
        return nil;
    }
    if (!descriptor.label) {
        descriptor.label = descriptor.fragmentFunction.name;
    }
    declareAuxiliaryAttachment(descriptor, device_);
    NSError *error = nil;
    pipeline = [device_ newRenderPipelineStateWithDescriptor:descriptor error:&error];
    if (!pipeline) {
        IPR_REPORT_ERROR("ShaderResources", "pipeline ", key, " failed: ", description(error));
    }
    return pipeline;
}

bool ShaderResources::usesHalfPrecisionShaders() {
    if (!usesHalfPrecisionShaders_) {
        #if TARGET_OS_SIMULATOR
        usesHalfPrecisionShaders_ = false;
        #else
        const SEL selector = NSSelectorFromString(@"supportsNativeHardwareFP16");
        const bool nativeHalf = [(id)device_ respondsToSelector:selector] &&
                                ((BOOL (*)(id, SEL))objc_msgSend)((id)device_, selector);
        usesHalfPrecisionShaders_ = nativeHalf || [device_ supportsFamily:MTLGPUFamilyApple1];
        #endif
    }
    return *usesHalfPrecisionShaders_;
}

bool ShaderResources::supportsImageBlocks() {
    if (!supportsImageBlocks_) {
        supportsImageBlocks_ = [device_ supportsFamily:MTLGPUFamilyApple4];
    }
    return *supportsImageBlocks_;
}

id<MTLComputePipelineState> ShaderResources::computePipeline(
    NSString *name,
    const std::string &key,
    std::initializer_list<std::pair<NSUInteger, bool>> constants,
    NSUInteger maxThreadsPerThreadgroup
) {
    const auto cached = computePipelines_.find(key);
    if (cached != computePipelines_.end()) {
        return cached->second;
    }
    __strong id<MTLComputePipelineState> &pipeline = computePipelines_[key];
    if (!library_) {
        return nil;
    }
    MTLFunctionConstantValues *values = [[MTLFunctionConstantValues alloc] init];
    for (const auto &constant : constants) {
        const bool value = constant.second;
        [values setConstantValue:&value type:MTLDataTypeBool atIndex:constant.first];
    }
    NSError *error = nil;
    id<MTLFunction> kernel = [library_ newFunctionWithName:name constantValues:values error:&error];
    if (!kernel) {
        IPR_REPORT_ERROR("ShaderResources", "function ", key, " failed: ", description(error));
        return nil;
    }
    MTLComputePipelineDescriptor *descriptor = [[MTLComputePipelineDescriptor alloc] init];
    descriptor.computeFunction = kernel;
    if (maxThreadsPerThreadgroup > 0) {
        descriptor.maxTotalThreadsPerThreadgroup = maxThreadsPerThreadgroup;
    }
    pipeline = [device_ newComputePipelineStateWithDescriptor:descriptor
                                                      options:MTLPipelineOptionNone
                                                   reflection:nil
                                                        error:&error];
    if (!pipeline) {
        IPR_REPORT_ERROR("ShaderResources", "compute pipeline ", key, " failed: ", description(error));
    }
    return pipeline;
}

id<MTLComputePipelineState> ShaderResources::computePipeline(NSString *name) {
    const std::string key = name.UTF8String;
    const auto cached = computePipelines_.find(key);
    if (cached != computePipelines_.end()) {
        return cached->second;
    }
    __strong id<MTLComputePipelineState> &pipeline = computePipelines_[key];
    id<MTLFunction> kernel = function(name);
    if (!kernel) {
        return nil;
    }
    NSError *error = nil;
    pipeline = [device_ newComputePipelineStateWithFunction:kernel error:&error];
    if (!pipeline) {
        IPR_REPORT_ERROR("ShaderResources", "compute pipeline ", key, " failed: ", description(error));
    }
    return pipeline;
}

} // namespace ipr::metal
