//
//  Created by ktiays on 2026/9/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Filters/FilterPassEncoding.h"
#include "Metal/RenderContent.h"
#include "Metal/RenderContext.h"
#include <array>
#include <cstring>

namespace ipr::metal {

bool encodeBackdropComposition(
    NSString *fragment,
    id<MTLTexture> target,
    const DeferredGroup &group,
    RenderContext &context,
    std::initializer_list<id<MTLTexture>> inputs,
    std::function<void(id<MTLRenderCommandEncoder>)> draw
) {
    if (!target || !context.shaderResources || !context.currentCommandBuffer || !context.fullScreenQuadBuffer ||
        ![target.device supportsFamily:MTLGPUFamilyApple2] || target.sampleCount != 1 ||
        (target.pixelFormat != MTLPixelFormatBGRA8Unorm && target.pixelFormat != MTLPixelFormatRGBA16Unorm &&
         target.pixelFormat != MTLPixelFormatRGBA16Float)) {
        return false;
    }
    const auto pipeline = context.shaderResources->fullScreenPipeline(fragment, target.pixelFormat);
    if (!pipeline) {
        return false;
    }
    // On a backdrop group's capture surface the target keeps the destination's pixel space; the
    // scissor and the placement move by the surface's origin, an integer.
    const bool groupSurface = context.groupSurface && target == texture(context.groupSurface);
    const double extentWidth = groupSurface ? context.groupSurfaceDestinationSize[0] : (double)target.width;
    const double extentHeight = groupSurface ? context.groupSurfaceDestinationSize[1] : (double)target.height;
    const double surfaceX = groupSurface ? context.groupSurfaceOrigin[0] : 0;
    const double surfaceY = groupSurface ? context.groupSurfaceOrigin[1] : 0;
    CGRect visible = CGRectIntersection(rect(group.rasterRect), projectionBounds(group.clipRect));
    visible = CGRectIntersection(visible, CGRectMake(0, 0, extentWidth / context.renderScale, extentHeight / context.renderScale));
    // The pixels whose centres the stage covers, as the composite of its result would draw them:
    // the stage is evaluated at each pixel's centre wherever it lies on the grid.
    const double x = std::ceil(CGRectGetMinX(visible) * context.renderScale - 0.5);
    const double y = std::ceil(CGRectGetMinY(visible) * context.renderScale - 0.5);
    const double width = std::ceil(CGRectGetMaxX(visible) * context.renderScale - 0.5) - x;
    const double height = std::ceil(CGRectGetMaxY(visible) * context.renderScale - 0.5) - y;
    const double originX = group.rasterRect.origin.x * context.renderScale;
    const double originY = group.rasterRect.origin.y * context.renderScale;
    for (const double value : {x, y, width, height, originX, originY}) {
        if (!std::isfinite(value)) {
            return false;
        }
    }
    if (width < 1 || height < 1 || x < surfaceX || y < surfaceY || x + width - surfaceX > target.width ||
        y + height - surfaceY > target.height) {
        return false;
    }
    const simd_float4 placement = simd_make_float4(originX - surfaceX, originY - surfaceY, group.opacity,
        (float)context.compositeClips.size());
    if (!context.currentRenderTask) {
        MTLRenderPassDescriptor *pass = makeRenderPassDescriptor(context.frameMetrics.get());
        pass.colorAttachments[0].texture = target;
        pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        RenderPassTask task = beginRenderPass(context.currentCommandBuffer, pass, context.frameMetrics.get());
        if (!task) {
            return false;
        }
        context.placeOnGroupSurface(task, target);
        context.currentRenderTask = task;
        if (context.frameMetrics) {
            context.frameMetrics->compositePasses += 1;
        }
    }
    const MTLScissorRect scissor{(NSUInteger)(x - surfaceX), (NSUInteger)(y - surfaceY), (NSUInteger)width, (NSUInteger)height};
    context.currentRenderTask.draw(inputs, [pipeline, scissor, quad = context.fullScreenQuadBuffer, placement, clips = compositeClipData(context),
                                               draw = std::move(draw)](id<MTLRenderCommandEncoder> encoder, const TaskPlacement &) {
        [encoder setRenderPipelineState:pipeline];
        [encoder setScissorRect:scissor];
        [encoder setVertexBuffer:quad offset:0 atIndex:0];
        [encoder setFragmentBytes:&placement length:sizeof(placement) atIndex:1];
        if (clips.empty()) {
            const shader::RoundedClipData none = {};
            [encoder setFragmentBytes:&none length:sizeof(none) atIndex:2];
        } else {
            [encoder setFragmentBytes:clips.data() length:clips.size() * sizeof(shader::RoundedClipData) atIndex:2];
        }
        draw(encoder);
    });
    // Every caller issues exactly one quad draw.
    recordDraw(context.frameMetrics.get(), pipeline, 1, (uint64_t)std::round(width) * (uint64_t)std::round(height));
    return true;
}

void encodeFullScreenPass(const FullScreenPass &pass, id<MTLBuffer> quad, id<MTLCommandBuffer> commandBuffer, ipr::FrameMetrics *metrics) {
    MTLRenderPassDescriptor *descriptor = makeRenderPassDescriptor(metrics);
    descriptor.colorAttachments[0].texture = pass.target;
    descriptor.colorAttachments[0].loadAction = pass.loadsTarget ? MTLLoadActionLoad : MTLLoadActionDontCare;
    descriptor.colorAttachments[0].storeAction = MTLStoreActionStore;
    RenderPassTask task = beginRenderPass(commandBuffer, descriptor, metrics);
    // What the draw binds, copied: the caller's uniforms live on its stack.
    struct Bindings {
        id<MTLRenderPipelineState> pipeline;
        id<MTLRenderPipelineState> outsidePipeline;
        id<MTLBuffer> quad;
        std::array<id<MTLTexture>, 8> inlineTextures;
        std::vector<id<MTLTexture>> textures;
        size_t textureCount = 0;
        id<MTLSamplerState> sampler;
        // The uniforms are copied in place when they fit, as almost all do.
        std::array<uint8_t, 512> inlineUniforms;
        std::vector<uint8_t> uniforms;
        NSUInteger uniformsLength = 0;
        std::vector<uint8_t> auxiliaryBytes;
        id<MTLBuffer> auxiliaryBuffer;
        id<MTLSamplerState> fieldSampler;
        std::vector<MTLScissorRect> outsideBands;
        std::optional<MTLScissorRect> support;
    };
    auto bindings = std::make_shared<Bindings>();
    bindings->pipeline = pass.pipeline;
    bindings->quad = quad;
    bindings->textureCount = pass.textures.size();
    if (pass.textures.size() <= bindings->inlineTextures.size()) {
        std::copy(pass.textures.begin(), pass.textures.end(), bindings->inlineTextures.begin());
    } else {
        bindings->textures = pass.textures;
    }
    bindings->sampler = pass.sampler;
    bindings->uniformsLength = pass.uniformsLength;
    if (pass.uniformsLength <= bindings->inlineUniforms.size()) {
        std::memcpy(bindings->inlineUniforms.data(), pass.uniforms, pass.uniformsLength);
    } else {
        bindings->uniforms.assign((const uint8_t *)pass.uniforms, (const uint8_t *)pass.uniforms + pass.uniformsLength);
    }
    if (pass.auxiliaryBuffer) {
        bindings->auxiliaryBuffer = pass.auxiliaryBuffer;
    } else if (pass.auxiliaryBytes) {
        bindings->auxiliaryBytes.assign((const uint8_t *)pass.auxiliaryBytes, (const uint8_t *)pass.auxiliaryBytes + pass.auxiliaryLength);
    }
    bindings->fieldSampler = pass.fieldSampler;
    const NSUInteger width = pass.target.width;
    const NSUInteger height = pass.target.height;
    if (pass.support && pass.outsidePipeline) {
        const MTLScissorRect support = *pass.support;
        const NSUInteger right = support.x + support.width;
        const NSUInteger bottom = support.y + support.height;
        // The bands around the support: full-width rows above and below, then the sides.
        const MTLScissorRect bands[4] = {
            {0, 0, width, support.y},
            {0, bottom, width, height - bottom},
            {0, support.y, support.x, support.height},
            {right, support.y, width - right, support.height},
        };
        bindings->outsidePipeline = pass.outsidePipeline;
        for (const MTLScissorRect &band : bands) {
            if (band.width == 0 || band.height == 0) {
                continue;
            }
            bindings->outsideBands.push_back(band);
            recordDraw(metrics, pass.outsidePipeline, 1, (uint64_t)band.width * band.height);
        }
        if (support.width > 0 && support.height > 0) {
            bindings->support = support;
            recordDraw(metrics, pass.pipeline, 1, (uint64_t)support.width * support.height);
        }
    } else {
        recordDraw(metrics, pass.pipeline, 1, (uint64_t)width * height);
    }
    task.drawReading(pass.textures.data(), pass.textures.size(), [bindings](id<MTLRenderCommandEncoder> encoder, const TaskPlacement &) {
        const Bindings &bound = *bindings;
        [encoder setRenderPipelineState:bound.pipeline];
        [encoder setVertexBuffer:bound.quad offset:0 atIndex:0];
        for (NSUInteger index = 0; index < bound.textureCount; ++index) {
            [encoder setFragmentTexture:bound.textures.empty() ? bound.inlineTextures[index] : bound.textures[index] atIndex:index];
        }
        [encoder setFragmentSamplerState:bound.sampler atIndex:0];
        [encoder setFragmentBytes:bound.uniforms.empty() ? bound.inlineUniforms.data() : bound.uniforms.data() length:bound.uniformsLength atIndex:0];
        if (bound.auxiliaryBuffer) {
            [encoder setFragmentBuffer:bound.auxiliaryBuffer offset:0 atIndex:1];
        } else if (!bound.auxiliaryBytes.empty()) {
            [encoder setFragmentBytes:bound.auxiliaryBytes.data() length:bound.auxiliaryBytes.size() atIndex:1];
        }
        if (bound.fieldSampler) {
            [encoder setFragmentSamplerState:bound.fieldSampler atIndex:1];
        }
        if (bound.outsidePipeline) {
            [encoder setRenderPipelineState:bound.outsidePipeline];
            for (const MTLScissorRect &band : bound.outsideBands) {
                [encoder setScissorRect:band];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
            }
            if (bound.support) {
                [encoder setRenderPipelineState:bound.pipeline];
                [encoder setScissorRect:*bound.support];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
            }
            return;
        }
        [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    });
    task.end();
}

id<MTLTexture> encodeColorFilterPass(RenderContext &context, std::vector<id<MTLTexture>> textures, NSString *fragment, const void *uniforms, NSUInteger uniformsLength, bool mipmappedSampling) {
    ShaderResources *resources = context.shaderResources.get();
    if (!resources || !context.fullScreenQuadBuffer || !context.currentCommandBuffer) {
        return nil;
    }
    id<MTLRenderPipelineState> pipeline = resources->fullScreenPipeline(fragment, context.intermediatePixelFormat());
    const NSUInteger width = (NSUInteger)context.drawablePixelSize.width;
    const NSUInteger height = (NSUInteger)context.drawablePixelSize.height;
    if (!pipeline || width == 0 || height == 0) {
        return nil;
    }
    id<MTLTexture> output = context.acquireTemporaryTexture(width, height, context.intermediatePixelFormat(), MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
    if (!output) {
        return nil;
    }
    encodeFullScreenPass({ .pipeline = pipeline, .target = output, .textures = std::move(textures), .sampler = resources->sampler(mipmappedSampling),
                           .uniforms = uniforms, .uniformsLength = uniformsLength },
        context.fullScreenQuadBuffer, context.currentCommandBuffer, context.frameMetrics.get());
    return output;
}

} // namespace ipr::metal
