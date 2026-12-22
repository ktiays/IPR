//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Filters/VariableBlurFilter.h"
#include "Metal/Filters/FilterPassEncoding.h"
#include "Metal/Filters/DirectFilterExecution.h"
#include "Metal/PixelFormat.h"
#include "Metal/ShaderResources.h"
#include "Metal/Shaders/ShaderTypes.h"
#include <algorithm>
#include <cmath>

namespace ipr::metal {

namespace {
/// A transparent result of the context's drawable size, cleared by a pass of its own.
ipr::rendering::SurfaceRef transparentSurface(MTLPixelFormat format, RenderContext &context) {
    const auto size = context.drawablePixelSize;
    id<MTLCommandBuffer> commandBuffer = context.currentCommandBuffer;
    if (!(size.width > 0) || !(size.height > 0) || !commandBuffer) {
        return nullptr;
    }
    id<MTLTexture> texture = context.acquireTemporaryTexture(
        (NSUInteger)size.width,
        (NSUInteger)size.height,
        format,
        MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead
    );
    if (!texture) {
        return nullptr;
    }
    MTLRenderPassDescriptor *pass = makeRenderPassDescriptor(context.frameMetrics.get());
    pass.colorAttachments[0].texture = texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 0.0);
    RenderPassTask task = beginRenderPass(commandBuffer, pass, context.frameMetrics.get());
    if (!task) {
        context.releaseTemporaryTexture(texture);
        return nullptr;
    }
    task.end();
    return context.surface(texture);
}
} // namespace

ipr::rendering::SurfaceRef drawVariableBlurSurface(
    const ipr::rendering::VariableBlurDraw &draw,
    RenderContext &context,
    std::string &failure
) {
    const MTLPixelFormat format = ipr::metal::pixelFormat(draw.format);
    if (draw.transparent) {
        return transparentSurface(format, context);
    }
    const auto &input = draw.input;
    id<MTLCommandBuffer> commandBuffer = context.currentCommandBuffer;
    id<MTLBuffer> quad = context.fullScreenQuadBuffer;
    ShaderResources *resources = context.shaderResources.get();
    if (!input || !resources || !quad || !commandBuffer) {
        return nullptr;
    }
    id<MTLComputePipelineState> copyPipeline =
        resources->computePipeline(ipr::metal::shaderFunction::variableBlurCopyKernel);
    id<MTLComputePipelineState> downsamplePipeline =
        resources->computePipeline(ipr::metal::shaderFunction::variableBlurDownsampleKernel);
    id<MTLRenderPipelineState> blurPipeline = resources->fullScreenPipeline(ipr::metal::shaderFunction::variableBlurFragment, format);
    if (!copyPipeline || !downsamplePipeline || !blurPipeline) {
        failure = "variable blur pipelines are unavailable";
        return nullptr;
    }
    const auto drawableSize = context.drawablePixelSize;
    const NSUInteger width = (NSUInteger)drawableSize.width, height = (NSUInteger)drawableSize.height;
    const double renderScale = context.renderScale;
    const SubcontentRegion inputRegion = ipr::metal::contentRegion(*input, renderScale);
    const auto &chainLayout = draw.chain;
    const int levels = chainLayout.count();
    const NSUInteger chainWidth = chainLayout.width(), chainHeight = chainLayout.height();
    id<MTLTexture> chain = context.acquireTemporaryTexture(
        chainWidth,
        chainHeight,
        format,
        MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | MTLTextureUsagePixelFormatView,
        {.mipmapped = true}
    );
    if (!chain || (int)chain.mipmapLevelCount < levels) {
        if (chain) {
            context.releaseTemporaryTexture(chain);
        }
        return nullptr;
    }
    std::vector<id<MTLTexture>> views;
    views.reserve(levels);
    for (int level = 0; level < levels; ++level) {
        views.push_back([chain newTextureViewWithPixelFormat:chain.pixelFormat
                                                 textureType:MTLTextureType2D
                                                      levels:NSMakeRange(level, 1)
                                                      slices:NSMakeRange(0, 1)]);
    }
    id<MTLTexture> sampled = [chain newTextureViewWithPixelFormat:chain.pixelFormat
                                                      textureType:MTLTextureType2D
                                                           levels:NSMakeRange(0, levels)
                                                           slices:NSMakeRange(0, 1)];

    const simd_float2 chainOrigin = simd_make_float2((float)-chainLayout.originX, (float)-chainLayout.originY);
    ipr::shader::VariableBlurCopyUniforms copy = {};
    copy.input = inputRegion.inputRegion();
    copy.origin = chainOrigin;
    copy.width = (uint32_t)chainWidth;
    copy.height = (uint32_t)chainHeight;
    id<MTLTexture> inputTexture = ipr::metal::texture(input->surface);
    id<MTLSamplerState> inputSampler = resources->sampler(input->mipmapped);
    id<MTLSamplerState> levelSampler = resources->sampler(false);
    encodeComputePass(
        commandBuffer,
        context.frameMetrics.get(),
        {inputTexture},
        {chain},
        [copyPipeline,
         downsamplePipeline,
         inputTexture,
         inputSampler,
         levelSampler,
         views,
         copy,
         levels,
         chainWidth,
         chainHeight](id<MTLComputeCommandEncoder> encoder) {
            const MTLSize group = MTLSizeMake(16, 16, 1);
            [encoder setComputePipelineState:copyPipeline];
            [encoder setTexture:inputTexture atIndex:0];
            [encoder setTexture:views[0] atIndex:1];
            [encoder setSamplerState:inputSampler atIndex:0];
            [encoder setBytes:&copy length:sizeof(copy) atIndex:0];
            [encoder dispatchThreadgroups:MTLSizeMake((chainWidth + 15) / 16, (chainHeight + 15) / 16, 1)
                    threadsPerThreadgroup:group];
            [encoder setComputePipelineState:downsamplePipeline];
            [encoder setSamplerState:levelSampler atIndex:0];
            for (int level = 1; level < levels; ++level) {
                ipr::shader::VariableBlurDownsampleUniforms downsample = {};
                downsample.width = (uint32_t)(chainWidth >> level);
                downsample.height = (uint32_t)(chainHeight >> level);
                downsample.texel = simd_make_float2(1.0f / downsample.width, 1.0f / downsample.height);
                [encoder setTexture:views[level - 1] atIndex:0];
                [encoder setTexture:views[level] atIndex:1];
                [encoder setBytes:&downsample length:sizeof(downsample) atIndex:0];
                [encoder
                     dispatchThreadgroups:MTLSizeMake(
                                              (downsample.width + 15) / 16, (downsample.height + 15) / 16, 1
                                          )
                    threadsPerThreadgroup:group];
            }
        }
    );

    ipr::shader::VariableBlurUniforms uniforms = {};
    uniforms.inputFrameMin = inputRegion.frameMinPx;
    uniforms.inputFrameMax = inputRegion.frameMaxPx;
    uniforms.chainOrigin = chainOrigin;
    uniforms.chainSize = simd_make_float2((float)chainWidth, (float)chainHeight);
    uniforms.tap = simd_make_float2(0.25f / chainWidth, 0.25f / chainHeight);
    uniforms.drawableSize = simd_make_float2((float)width, (float)height);
    uniforms.maxBlur = draw.maxBlur;
    uniforms.fillRadius = draw.fillRadius;
    uniforms.darkenOpacity = draw.darkenOpacity;
    uniforms.lightenOpacity = draw.lightenOpacity;
    uniforms.normalOpacity = draw.normalOpacity;
    uniforms.drawsFill = draw.drawsFill;
    uniforms.normalizesEdges = draw.normalizesEdges;
    uniforms.fade = draw.fade;
    id<MTLTexture> maskTexture = inputTexture;   // placeholder binding when unused
    if (draw.hasMask) {
        uniforms.hasMask = 1;
        if (draw.mask) {
            const SubcontentRegion maskRegion = ipr::metal::contentRegion(*draw.mask, renderScale);
            uniforms.maskAtlasRect = maskRegion.atlasRect;
            uniforms.maskSampleRect = maskRegion.sampleRect;
            uniforms.maskFrameMin = maskRegion.frameMinPx;
            uniforms.maskFrameMax = maskRegion.frameMaxPx;
            maskTexture = ipr::metal::texture(draw.mask->surface);
        }
        // A bound mask that produced nothing this frame covers nothing: no blur anywhere (its frame
        // stays empty).
    }
    id<MTLTexture> fillMaskTexture = inputTexture; // placeholder binding when unused
    if (draw.hasFillMask) {
        uniforms.hasFillMask = 1;
        if (draw.fillMask) {
            const SubcontentRegion maskRegion = ipr::metal::contentRegion(*draw.fillMask, renderScale);
            uniforms.fillMaskAtlasRect = maskRegion.atlasRect;
            uniforms.fillMaskSampleRect = maskRegion.sampleRect;
            uniforms.fillMaskFrameMin = maskRegion.frameMinPx;
            uniforms.fillMaskFrameMax = maskRegion.frameMaxPx;
            fillMaskTexture = ipr::metal::texture(draw.fillMask->surface);
        }
    }
    id<MTLTexture> output = context.acquireTemporaryTexture(
        width, height, format, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead
    );
    if (!output) {
        context.releaseTemporaryTexture(chain);
        return nullptr;
    }
    encodeFullScreenPass(
        {.pipeline = blurPipeline,
         .target = output,
         .textures = {sampled, maskTexture, fillMaskTexture},
         .sampler = resources->sampler(true),
         .uniforms = &uniforms,
         .uniformsLength = sizeof(uniforms)},
        quad,
        commandBuffer,
        context.frameMetrics.get()
    );
    context.releaseTemporaryTexture(chain);
    return context.surface(output);
}

std::optional<FilterOutput> VariableBlurFilter::apply(const FilterInputs &inputs, RenderContext &context) {
    // A layer's variable blur is Core's (`drawVariableBlur`), executed here when the pass is applied directly.
    DirectFilterExecution execution(context);
    auto output = ipr::rendering::drawVariableBlur(filter_, inputs, execution, gate_);
    if (!output && !execution.failure.empty()) {
        gate_.report(ipr::DiagnosticLevel::Error, "VariableBlurFilter", execution.failure);
    }
    return output;
}

} // namespace ipr::metal
