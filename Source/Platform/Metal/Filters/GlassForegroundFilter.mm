//
//  Created by ktiays on 2026/9/19.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Filters/GlassForegroundFilter.h"
#include "Metal/Filters/DirectFilterExecution.h"
#include "Metal/Filters/GlassDraw.h"
#include <array>

namespace ipr::metal {

ipr::rendering::SurfaceRef drawGlassForegroundSurface(
    const ipr::rendering::GlassForegroundFilterDraw &draw,
    RenderContext &context,
    std::string &failure
) {
    ShaderResources *resources = context.shaderResources.get();
    id<MTLCommandBuffer> commandBuffer = context.currentCommandBuffer;
    id<MTLBuffer> quadBuffer = context.fullScreenQuadBuffer;
    if (!resources || !commandBuffer || !quadBuffer || !draw.input || !draw.input->surface) {
        return nullptr;
    }
    id<MTLTexture> sourceTexture = ipr::metal::texture(draw.input->surface);
    id<MTLTexture> shapeTexture = nil;
    if (!draw.sdf) {
        shapeTexture = draw.shape ? ipr::metal::texture(draw.shape->surface) : nil;
        if (!shapeTexture) {
            return nullptr;
        }
    }
    NSString *function = draw.sdf ? shaderFunction::glassForegroundSDFFragment : shaderFunction::glassForegroundTextureFragment;
    id<MTLRenderPipelineState> pipeline = resources->fullScreenPipeline(function, context.intermediatePixelFormat());
    const auto drawableSize = context.drawablePixelSize;
    id<MTLTexture> outputTexture = context.acquireTemporaryTexture(
        (NSUInteger)drawableSize.width,
        (NSUInteger)drawableSize.height,
        context.intermediatePixelFormat(),
        MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead
    );
    if (!pipeline || !outputTexture) {
        if (outputTexture) {
            context.releaseTemporaryTexture(outputTexture);
        }
        return nullptr;
    }
    MTLRenderPassDescriptor *descriptor = makeRenderPassDescriptor(context.frameMetrics.get());
    descriptor.colorAttachments[0].texture = outputTexture;
    descriptor.colorAttachments[0].loadAction = MTLLoadActionClear;
    descriptor.colorAttachments[0].storeAction = MTLStoreActionStore;
    descriptor.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 0.0);
    RenderPassTask task = beginRenderPass(commandBuffer, descriptor, context.frameMetrics.get());
    if (!task) {
        context.releaseTemporaryTexture(outputTexture);
        return nullptr;
    }

    struct Bindings {
        id<MTLRenderPipelineState> pipeline;
        id<MTLBuffer> quad;
        std::array<id<MTLTexture>, 2> textures;
        id<MTLSamplerState> sourceSampler;
        id<MTLSamplerState> shapeSampler;
        ipr::rendering::GlassForegroundParams params;
        shader::GlassDrawUniforms draw;
    };
    auto bindings = std::make_shared<Bindings>();
    bindings->pipeline = pipeline;
    bindings->quad = quadBuffer;
    bindings->textures = {sourceTexture, shapeTexture ?: sourceTexture};
    // Trilinear clamped sampler for the source; bilinear clamped sampler for the shape surface.
    bindings->sourceSampler = resources->sampler(true);
    bindings->shapeSampler = resources->sampler(false);
    bindings->params = draw.params;
    bindings->draw = glassDrawUniforms(draw.geometry);
    const NSUInteger textureCount = shapeTexture ? 2 : 1;
    task.drawReading(
        bindings->textures.data(),
        textureCount,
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
        }
    );
    recordDraw(context.frameMetrics.get(), pipeline, 1, (uint64_t)outputTexture.width * outputTexture.height);
    task.end();
    return context.surface(outputTexture);
}

std::optional<FilterOutput> GlassForegroundFilter::apply(const FilterInputs &inputs, RenderContext &context) {
    // A glass foreground is Core's (`drawGlassForeground`), executed here when the pass is applied directly.
    DirectFilterExecution execution(context);
    auto output = ipr::rendering::drawGlassForeground(filter_, inputs, execution, gate_);
    if (!output && !execution.failure.empty()) {
        gate_.report(ipr::DiagnosticLevel::Error, "GlassForegroundFilter", execution.failure);
    }
    return output;
}

} // namespace ipr::metal
