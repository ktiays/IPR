//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/SDF/SDFFieldPass.h"
#import <TargetConditionals.h>
#include "Metal/Filters/FilterPassEncoding.h"
#include "Metal/PixelFormat.h"
#include "Metal/ShaderResources.h"
#include "Metal/TaskRecorder.h"
#include <cmath>
#include <variant>
#include <vector>

namespace ipr::metal {

namespace {

constexpr MTLPixelFormat kFieldFormat = MTLPixelFormatRGBA16Float;

/// The pipeline drawing elements with `fragment` into a field surface, without blending: the union
/// and the subtraction blend in their fragment.
id<MTLRenderPipelineState> elementPipeline(ShaderResources &resources, NSString *fragment) {
    const std::string key = std::string("sdfElement/") + fragment.UTF8String;
    if (id<MTLRenderPipelineState> cached = resources.cachedRenderPipeline(key)) {
        return cached;
    }
    MTLRenderPipelineDescriptor *descriptor = [[MTLRenderPipelineDescriptor alloc] init];
    descriptor.vertexFunction = resources.function(shaderFunction::sdfElementVertex);
    descriptor.fragmentFunction = resources.function(fragment);
    descriptor.colorAttachments[0].pixelFormat = kFieldFormat;
    descriptor.colorAttachments[0].blendingEnabled = NO;
    return resources.renderPipeline(key, descriptor);
}

/// A full-screen pipeline writing `format` with premultiplied source-over blending: the key-fill
/// highlight's draws, the second over the first.
id<MTLRenderPipelineState> blendedEffectPipeline(ShaderResources &resources, NSString *fragment, MTLPixelFormat format) {
    const std::string key = std::string("sdfEffect/") + fragment.UTF8String + "/" + std::to_string(format);
    if (id<MTLRenderPipelineState> cached = resources.cachedRenderPipeline(key)) {
        return cached;
    }
    MTLRenderPipelineDescriptor *descriptor = [[MTLRenderPipelineDescriptor alloc] init];
    descriptor.vertexFunction = resources.function(shaderFunction::fullScreenVertex);
    descriptor.fragmentFunction = resources.function(fragment);
    descriptor.colorAttachments[0].pixelFormat = format;
    descriptor.colorAttachments[0].blendingEnabled = YES;
    descriptor.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
    descriptor.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;
    descriptor.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorOne;
    descriptor.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
    descriptor.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    descriptor.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    return resources.renderPipeline(key, descriptor);
}

simd_float2 vector(const std::array<float, 2> &value) {
    return simd_make_float2(value[0], value[1]);
}

simd_float4 vector(const std::array<float, 4> &value) {
    return simd_make_float4(value[0], value[1], value[2], value[3]);
}

/// Core's vertices in the shader's layout.
std::vector<shader::SDFElementVertex> shaderVertices(const std::vector<rendering::SDFElementVertex> &vertices) {
    std::vector<shader::SDFElementVertex> result;
    result.reserve(vertices.size());
    for (const auto &vertex : vertices) {
        result.push_back({vector(vertex.position), vector(vertex.coordinate)});
    }
    return result;
}

shader::SDFElementUniforms elementUniforms(const rendering::SDFElementDraw &draw) {
    shader::SDFElementUniforms uniforms = {};
    uniforms.radii = vector(draw.radii);
    uniforms.gradientMatrix = vector(draw.gradientMatrix);
    uniforms.halfSize = vector(draw.halfSize);
    uniforms.blend = vector(draw.cornerBlend);
    uniforms.targetSize = vector(draw.targetSize);
    uniforms.ovalization = draw.ovalization;
    uniforms.smoothness = draw.smoothness;
    uniforms.perCorner = draw.perCorner ? 1 : 0;
    return uniforms;
}

NSString *elementFragment(ipr::rendering::SDFElementBlend blend, bool readsTexture) {
    switch (blend) {
        case ipr::rendering::SDFElementBlend::Write:
            return shaderFunction::sdfElementWriteFragment;
        case ipr::rendering::SDFElementBlend::Union:
            return readsTexture ? shaderFunction::sdfElementUnionTextureFragment : shaderFunction::sdfElementUnionFragment;
        case ipr::rendering::SDFElementBlend::Subtraction:
            return readsTexture ? shaderFunction::sdfElementSubtractionTextureFragment : shaderFunction::sdfElementSubtractionFragment;
    }
    return shaderFunction::sdfElementWriteFragment;
}

struct ElementDraw {
    id<MTLRenderPipelineState> pipeline;
    /// The draw reads the field drawn before it.
    bool reads = false;
    /// Drawn with the element's corner function.
    std::vector<shader::SDFElementVertex> vertices;
    /// The nine-part edges and centre, drawn after them with the box function.
    std::vector<shader::SDFElementVertex> boxVertices;
    shader::SDFElementUniforms uniforms;
};

void encodeElementDraw(id<MTLRenderCommandEncoder> encoder, const ElementDraw &draw, id<MTLTexture> destination) {
    [encoder setRenderPipelineState:draw.pipeline];
    if (destination) {
        [encoder setFragmentTexture:destination atIndex:0];
    }
    shader::SDFElementUniforms uniforms = draw.uniforms;
    for (const auto *vertices : {&draw.vertices, &draw.boxVertices}) {
        if (vertices->empty()) {
            continue;
        }
        uniforms.box = vertices == &draw.boxVertices ? 1 : 0;
        [encoder setVertexBytes:vertices->data() length:vertices->size() * sizeof(shader::SDFElementVertex) atIndex:0];
        [encoder setVertexBytes:&uniforms length:sizeof(uniforms) atIndex:1];
        [encoder setFragmentBytes:&uniforms length:sizeof(uniforms) atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:vertices->size()];
    }
}

} // namespace

bool drawSDFField(const ipr::rendering::SDFFieldDraw &field, id<MTLTexture> texture, RenderContext &context) {
    ShaderResources *resources = context.shaderResources.get();
    if (!resources || !context.currentCommandBuffer || !texture) {
        return false;
    }
#if TARGET_OS_SIMULATOR
    // Without programmable blending, an element that reads the field reads a copy of it.
    constexpr bool readsTexture = true;
#else
    constexpr bool readsTexture = false;
#endif
    const MTLScissorRect fieldScissor{0, 0, field.scissorWidth, field.scissorHeight};
    std::vector<ElementDraw> draws;
    draws.reserve(field.elements.size());
    for (const auto &element : field.elements) {
        ElementDraw draw;
        draw.pipeline = elementPipeline(*resources, elementFragment(element.blendMode, readsTexture));
        if (!draw.pipeline) {
            return false;
        }
        draw.reads = element.blendMode != ipr::rendering::SDFElementBlend::Write;
        draw.vertices = shaderVertices(element.vertices);
        draw.boxVertices = shaderVertices(element.boxVertices);
        draw.uniforms = elementUniforms(element);
        draws.push_back(std::move(draw));
    }
    FrameMetrics *metrics = context.frameMetrics.get();
    if (metrics) {
        metrics->sdfFieldSurfaces += 1;
        metrics->sdfFieldPixels += (uint64_t)field.pixelWidth * field.pixelHeight;
        metrics->sdfElementDraws += draws.size();
    }
    const auto openPass = [&](MTLLoadAction load) {
        MTLRenderPassDescriptor *pass = makeRenderPassDescriptor(metrics);
        pass.colorAttachments[0].texture = texture;
        pass.colorAttachments[0].loadAction = load;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
        return beginRenderPass(context.currentCommandBuffer, pass, metrics);
    };
    if (!readsTexture) {
        RenderPassTask task = openPass(MTLLoadActionClear);
        for (auto &draw : draws) {
            recordDraw(metrics, draw.pipeline, 1, 0, field.layer);
            task.draw([draw = std::move(draw),
                       fieldScissor](id<MTLRenderCommandEncoder> encoder, const TaskPlacement &) {
                [encoder setScissorRect:fieldScissor];
                encodeElementDraw(encoder, draw, nil);
            });
        }
        task.end();
        return true;
    }
    // The simulator: each element reading the field is drawn in a pass of its own over a copy of what was
    // drawn before it.
    id<MTLTexture> copy = nil;
    RenderPassTask task = openPass(MTLLoadActionClear);
    for (auto &draw : draws) {
        const bool reads = draw.reads;
        if (reads) {
            task.end();
            if (!copy) {
                copy = context.acquireTemporaryTexture(field.scissorWidth, field.scissorHeight, kFieldFormat, MTLTextureUsageShaderRead);
                if (!copy) {
                    return false;
                }
            }
            encodeCopyPass(
                context.currentCommandBuffer,
                metrics,
                texture,
                MTLOriginMake(0, 0, 0),
                MTLSizeMake(field.scissorWidth, field.scissorHeight, 1),
                copy,
                MTLOriginMake(0, 0, 0)
            );
            task = openPass(MTLLoadActionLoad);
        }
        recordDraw(metrics, draw.pipeline, 1, 0, field.layer);
        id<MTLTexture> destination = reads ? copy : nil;
        if (destination) {
            task.draw(
                {destination},
                [draw = std::move(draw),
                 destination,
                 fieldScissor](id<MTLRenderCommandEncoder> encoder, const TaskPlacement &) {
                    [encoder setScissorRect:fieldScissor];
                    encodeElementDraw(encoder, draw, destination);
                }
            );
        } else {
            task.draw([draw = std::move(draw),
                       fieldScissor](id<MTLRenderCommandEncoder> encoder, const TaskPlacement &) {
                [encoder setScissorRect:fieldScissor];
                encodeElementDraw(encoder, draw, nil);
            });
        }
    }
    task.end();
    if (copy) {
        context.releaseTemporaryTexture(copy);
    }
    return true;
}

SDFEffectDraws encodeSDFEffectDraws(const ipr::rendering::SDFEffectDraws &effect) {
    SDFEffectDraws result;
    result.format = pixelFormat(effect.format);
    const auto field = fieldInput(effect.field);
    const auto append = [&](NSString *fragment, const auto &uniforms) {
        SDFEffectDraw draw;
        draw.fragment = fragment;
        draw.uniforms.assign((const uint8_t *)&uniforms, (const uint8_t *)&uniforms + sizeof(uniforms));
        result.draws.push_back(std::move(draw));
    };
    for (const auto &operation : effect.operations) {
        if (const auto *displacement = std::get_if<ipr::rendering::SDFGlassDisplacementDraw>(&operation)) {
            shader::SDFGlassDisplacementUniforms uniforms = {};
            uniforms.field = field;
            uniforms.parameters = vector(displacement->parameters);
            uniforms.rotation = vector(displacement->rotation);
            append(shaderFunction::sdfGlassDisplacementFragment, uniforms);
        } else if (const auto *lights = std::get_if<ipr::rendering::SDFKeyFillHighlightDraw>(&operation)) {
            shader::SDFKeyFillHighlightUniforms uniforms = {};
            uniforms.field = field;
            uniforms.first = vector(lights->first);
            uniforms.second = vector(lights->second);
            uniforms.firstDirection = vector(lights->firstDirection);
            uniforms.secondDirection = vector(lights->secondDirection);
            uniforms.firstColor = vector(lights->firstColor);
            uniforms.secondColor = vector(lights->secondColor);
            uniforms.curvature = lights->curvature;
            uniforms.effectOffset = lights->effectOffset;
            uniforms.normalizesDistance = lights->normalizesDistance ? 1 : 0;
            append(shaderFunction::sdfKeyFillHighlightFragment, uniforms);
        } else if (const auto *diffuse = std::get_if<ipr::rendering::SDFDiffuseKeyFillHighlightDraw>(&operation)) {
            shader::SDFDiffuseKeyFillHighlightUniforms uniforms = {};
            uniforms.field = field;
            uniforms.key = vector(diffuse->key);
            uniforms.fill = vector(diffuse->fill);
            uniforms.diffuseKey = vector(diffuse->diffuseKey);
            uniforms.diffuseFill = vector(diffuse->diffuseFill);
            uniforms.keyColor = vector(diffuse->keyColor);
            uniforms.fillColor = vector(diffuse->fillColor);
            uniforms.keyDirection = vector(diffuse->keyDirection);
            uniforms.curvature = diffuse->curvature;
            uniforms.effectOffset = diffuse->effectOffset;
            uniforms.normalizesDistance = diffuse->normalizesDistance ? 1 : 0;
            append(shaderFunction::sdfDiffuseKeyFillHighlightFragment, uniforms);
        } else if (const auto *visualization = std::get_if<ipr::rendering::SDFVisualizationDraw>(&operation)) {
            shader::SDFVisualizationUniforms uniforms = {};
            uniforms.field = field;
            uniforms.frequency = visualization->frequency;
            uniforms.effectOffset = visualization->effectOffset;
            append(shaderFunction::sdfVisualizationFragment, uniforms);
        }
    }
    return result;
}

id<MTLTexture> drawSDFEffect(
    const ipr::rendering::SDFEffectDraws &effect,
    const RenderContent &field,
    MTLScissorRect scissor,
    RenderContext &context
) {
    ShaderResources *resources = context.shaderResources.get();
    const NSUInteger width = (NSUInteger)context.drawablePixelSize.width;
    const NSUInteger height = (NSUInteger)context.drawablePixelSize.height;
    if (!resources || !context.currentCommandBuffer || !context.fullScreenQuadBuffer || width == 0 || height == 0) {
        return nil;
    }
    id<MTLTexture> fieldTexture = ipr::metal::texture(field.surface) ? ipr::metal::texture(field.surface) : resources->placeholderTexture();
    id<MTLSamplerState> nearest = resources->sampler(ContentFilter::Nearest, ContentFilter::Nearest, false);
    FrameMetrics *metrics = context.frameMetrics.get();
    const auto prepared = encodeSDFEffectDraws(effect);
    const MTLPixelFormat format = prepared.format;

    struct EffectDraw {
        id<MTLRenderPipelineState> pipeline;
        std::vector<uint8_t> uniforms;
    };

    std::vector<EffectDraw> draws;
    for (const auto &draw : prepared.draws) {
        auto pipeline = effect.blends ? blendedEffectPipeline(*resources, draw.fragment, format)
                              : resources->fullScreenPipeline(draw.fragment, format);
        draws.push_back({pipeline, draw.uniforms});
    }
    for (const auto &draw : draws) {
        if (!draw.pipeline) {
            return nil;
        }
    }
    id<MTLTexture> output = context.acquireTemporaryTexture(width, height, format, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
    if (!output) {
        return nil;
    }
    MTLRenderPassDescriptor *pass = makeRenderPassDescriptor(metrics);
    pass.colorAttachments[0].texture = output;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
    RenderPassTask task = beginRenderPass(context.currentCommandBuffer, pass, metrics);
    const uint64_t pixels = (uint64_t)scissor.width * scissor.height;
    for (auto &draw : draws) {
        recordDraw(metrics, draw.pipeline, 1, pixels, effect.layer);
        task.draw({fieldTexture}, [draw = std::move(draw), quad = context.fullScreenQuadBuffer, fieldTexture, nearest, scissor](
                                     id<MTLRenderCommandEncoder> encoder, const TaskPlacement &) {
            [encoder setRenderPipelineState:draw.pipeline];
            [encoder setVertexBuffer:quad offset:0 atIndex:0];
            [encoder setFragmentTexture:fieldTexture atIndex:0];
            [encoder setFragmentSamplerState:nearest atIndex:0];
            [encoder setFragmentBytes:draw.uniforms.data() length:draw.uniforms.size() atIndex:0];
            [encoder setScissorRect:scissor];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
        });
    }
    task.end();
    if (metrics) {
        metrics->sdfEffectDraws += draws.size();
    }
    return output;
}

} // namespace ipr::metal
