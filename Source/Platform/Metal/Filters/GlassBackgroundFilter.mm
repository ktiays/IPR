//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Filters/GlassBackgroundFilter.h"
#include "Metal/Filters/BlurMipmap.h"
#include "Metal/Filters/DirectFilterExecution.h"
#include "Metal/Filters/GlassDraw.h"
#include "Rendering/GlassBackgroundRender.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace ipr::metal {

// MARK: - Blur chain

std::optional<BackdropChain> prepareBlurMipmap(
    const SubcontentRegion &region,
    id<MTLTexture> inputTexture,
    bool inputMipmapped,
    const rendering::VariableBlurChain &layout,
    RenderContext &context
) {
    ShaderResources *resources = context.shaderResources.get();
    id<MTLCommandBuffer> commandBuffer = context.currentCommandBuffer;
    if (!resources || !commandBuffer) {
        return std::nullopt;
    }
    id<MTLComputePipelineState> copyPipeline =
        resources->computePipeline(ipr::metal::shaderFunction::variableBlurMirrorCopyKernel);
    id<MTLComputePipelineState> downsamplePipeline =
        resources->computePipeline(ipr::metal::shaderFunction::variableBlurDownsampleKernel);
    if (!copyPipeline || !downsamplePipeline) {
        return std::nullopt;
    }
    const simd_double2 frameMin = simd_make_double2(region.frameMinPx.x, region.frameMinPx.y);
    const simd_double2 frameMax = simd_make_double2(region.frameMaxPx.x, region.frameMaxPx.y);
    const double minX = layout.originX;
    const double minY = layout.originY;
    const bool skipsBaseLevel = layout.skipsBaseLevel;
    const NSUInteger width = layout.width();
    const NSUInteger height = layout.height();
    const int count = layout.count();
    id<MTLTexture> texture = context.acquireTemporaryTexture(
        width,
        height,
        context.intermediatePixelFormat(),
        MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | MTLTextureUsagePixelFormatView,
        {.mipmapped = true}
    );
    if (!texture || (int)texture.mipmapLevelCount < count) {
        if (texture) {
            context.releaseTemporaryTexture(texture);
        }
        return std::nullopt;
    }
    std::vector<id<MTLTexture>> views;
    views.reserve(count);
    for (int level = 0; level < count; ++level) {
        views.push_back([texture newTextureViewWithPixelFormat:texture.pixelFormat
                                                   textureType:MTLTextureType2D
                                                        levels:NSMakeRange(level, 1)
                                                        slices:NSMakeRange(0, 1)]);
    }
    id<MTLTexture> sampled = [texture newTextureViewWithPixelFormat:texture.pixelFormat
                                                        textureType:MTLTextureType2D
                                                             levels:NSMakeRange(0, count)
                                                             slices:NSMakeRange(0, 1)];
    ipr::shader::VariableBlurMirrorCopyUniforms copy = {};
    copy.input = region.inputRegion();
    copy.origin = simd_make_float2((float)-minX, (float)-minY);
    copy.clampMin = simd_make_float2((float)std::round(frameMin.x), (float)std::round(frameMin.y));
    copy.clampMax = simd_make_float2((float)std::round(frameMax.x) - 1, (float)std::round(frameMax.y) - 1);
    copy.width = (uint32_t)width;
    copy.height = (uint32_t)height;
    copy.skipsBaseLevel = skipsBaseLevel;
    id<MTLSamplerState> inputSampler = resources->sampler(inputMipmapped);
    id<MTLSamplerState> levelSampler = resources->sampler(false);
    encodeComputePass(
        commandBuffer,
        context.frameMetrics.get(),
        {inputTexture},
        {texture},
        [copyPipeline,
         downsamplePipeline,
         inputTexture,
         inputSampler,
         levelSampler,
         views,
         copy,
         count,
         width,
         height](id<MTLComputeCommandEncoder> encoder) mutable {
            const MTLSize group = MTLSizeMake(16, 16, 1);
            [encoder setComputePipelineState:copyPipeline];
            [encoder setTexture:inputTexture atIndex:0];
            [encoder setTexture:views[0] atIndex:1];
            [encoder setSamplerState:inputSampler atIndex:0];
            [encoder setBytes:&copy length:sizeof(copy) atIndex:0];
            [encoder dispatchThreadgroups:MTLSizeMake((width + 15) / 16, (height + 15) / 16, 1)
                    threadsPerThreadgroup:group];
            [encoder setComputePipelineState:downsamplePipeline];
            [encoder setSamplerState:levelSampler atIndex:0];
            for (int level = 1; level < count; ++level) {
                ipr::shader::VariableBlurDownsampleUniforms downsample = {};
                downsample.width = (uint32_t)(width >> level);
                downsample.height = (uint32_t)(height >> level);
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
    BackdropChain chain;
    chain.texture = context.surface(texture);
    chain.sampled = context.surface(sampled);
    chain.origin = floatPair(simd_make_float2((float)-minX, (float)-minY));
    chain.size = floatPair(simd_make_float2((float)width, (float)height));
    chain.scale = skipsBaseLevel ? 0.5f : 1.0f;
    return chain;
}

// MARK: - Draw

ipr::rendering::SurfaceRef drawGlassBackgroundSurface(
    const ipr::rendering::GlassBackgroundFilterDraw &draw,
    RenderContext &context,
    std::string &failure
) {
    ShaderResources *resources = context.shaderResources.get();
    id<MTLCommandBuffer> commandBuffer = context.currentCommandBuffer;
    id<MTLBuffer> quadBuffer = context.fullScreenQuadBuffer;
    if (!resources || !commandBuffer || !quadBuffer || !draw.input || !draw.input->surface) {
        return nullptr;
    }
    // The source: the chain built here of the input, the group's chain, or the input itself.
    std::optional<BackdropChain> ownChain;
    id<MTLTexture> sourceTexture = ipr::metal::texture(draw.input->surface);
    if (draw.chain) {
        const SubcontentRegion region = ipr::metal::contentRegion(*draw.input, draw.chainRenderScale);
        ownChain = prepareBlurMipmap(region, sourceTexture, draw.input->mipmapped, *draw.chain, context);
        if (!ownChain) {
            failure = "the blur chain could not be built";
            return nullptr;
        }
        sourceTexture = ipr::metal::texture(ownChain->sampled);
    } else if (draw.groupChain) {
        sourceTexture = ipr::metal::texture(draw.groupChain->sampled);
    }
    const auto releaseChain = [&] {
        if (ownChain) {
            context.releaseTemporaryTexture(ipr::metal::texture(ownChain->texture));
        }
    };
    id<MTLTexture> shapeTexture = nil;
    if (!draw.sdf) {
        shapeTexture = draw.shape ? ipr::metal::texture(draw.shape->surface) : nil;
        if (!shapeTexture) {
            releaseChain();
            return nullptr;
        }
    }

    NSString *function = draw.sdf ? shaderFunction::glassBackgroundSDFFragment : shaderFunction::glassBackgroundTextureFragment;
    id<MTLRenderPipelineState> pipeline = resources->fullScreenPipeline(function, context.intermediatePixelFormat());
    if (!pipeline) {
        releaseChain();
        return nullptr;
    }
    const auto drawableSize = context.drawablePixelSize;
    id<MTLTexture> outputTexture = context.acquireTemporaryTexture((NSUInteger)drawableSize.width,
        (NSUInteger)drawableSize.height, context.intermediatePixelFormat(), MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
    if (!outputTexture) {
        releaseChain();
        return nullptr;
    }

    MTLRenderPassDescriptor *renderPassDescriptor = makeRenderPassDescriptor(context.frameMetrics.get());
    renderPassDescriptor.colorAttachments[0].texture = outputTexture;
    renderPassDescriptor.colorAttachments[0].loadAction = MTLLoadActionClear;
    renderPassDescriptor.colorAttachments[0].storeAction = MTLStoreActionStore;
    renderPassDescriptor.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 0.0);
    RenderPassTask task = beginRenderPass(commandBuffer, renderPassDescriptor, context.frameMetrics.get());
    if (!task) {
        releaseChain();
        context.releaseTemporaryTexture(outputTexture);
        return nullptr;
    }
    struct Bindings {
        id<MTLRenderPipelineState> pipeline;
        id<MTLBuffer> quad;
        std::array<id<MTLTexture>, 2> textures;
        id<MTLSamplerState> sourceSampler;
        id<MTLSamplerState> shapeSampler;
        ipr::rendering::GlassBackgroundParams params;
        shader::GlassDrawUniforms draw;
    };
    auto bindings = std::make_shared<Bindings>();
    bindings->pipeline = pipeline;
    bindings->quad = quadBuffer;
    bindings->textures = {sourceTexture, shapeTexture ?: sourceTexture};
    // Trilinear clamped sampler for the source mip chain; bilinear clamped sampler for the shape surface.
    bindings->sourceSampler = resources->sampler(true);
    bindings->shapeSampler = resources->sampler(false);
    bindings->params = draw.glass.params;
    bindings->draw = glassDrawUniforms(draw.geometry);
    const NSUInteger textureCount = shapeTexture ? 2 : 1;
    task.drawReading(bindings->textures.data(), textureCount,
        [bindings, textureCount](id<MTLRenderCommandEncoder> encoder, const TaskPlacement &) {
            const Bindings &bound = *bindings;
            [encoder setRenderPipelineState:bound.pipeline];
            [encoder setVertexBuffer:bound.quad offset:0 atIndex:0];
            for (NSUInteger index = 0; index < textureCount; ++index) {
                [encoder setFragmentTexture:bound.textures[index] atIndex:index];
            }
            [encoder setFragmentSamplerState:bound.sourceSampler atIndex:0];
            [encoder setFragmentSamplerState:bound.shapeSampler atIndex:1];
            [encoder setFragmentBytes:&bound.params length:sizeof(bound.params) atIndex:0];
            [encoder setFragmentBytes:&bound.draw length:sizeof(bound.draw) atIndex:1];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
        });
    recordDraw(context.frameMetrics.get(), pipeline, 1, (uint64_t)outputTexture.width * outputTexture.height);
    task.end();

    // The group's chain belongs to the group; the renderer returns it after its last member.
    releaseChain();
    return context.surface(outputTexture);
}

// MARK: - Apply

std::optional<FilterOutput> GlassBackgroundFilter::apply(const FilterInputs &inputs, RenderContext &context) {
    // A glass background is Core's (`drawGlassBackground`), executed here when the pass is applied directly.
    DirectFilterExecution execution(context);
    auto output = ipr::rendering::drawGlassBackground(filter_, inputs, execution, gate_);
    if (!output && !execution.failure.empty()) {
        gate_.report(ipr::DiagnosticLevel::Error, "GlassBackgroundFilter", execution.failure);
    }
    return output;
}

} // namespace ipr::metal
