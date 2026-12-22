//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Filters/ColorMatrixNode.h"
#include "Metal/Filters/FilterPassEncoding.h"
#include "Metal/ShaderResources.h"
#include "Rendering/FilterNode.h"

namespace ipr::metal {

std::optional<FilterOutput> emitColorMatrixNode(const ipr::rendering::FilterChainNode &node, const RenderContent &input,
    RenderContext &context, bool inPlace) {
    if (!input.surface || input.encoding.kind != ipr::RenderContentKind::Color || !node.colorMatrix) {
        return std::nullopt;
    }
    ShaderResources *resources = context.shaderResources.get();
    if (!resources || !context.fullScreenQuadBuffer || !context.currentCommandBuffer) {
        return std::nullopt;
    }
    const bool opaque = input.samplesOpaqueSurface();
    const auto draw = ipr::rendering::emitColorMatrix(*node.colorMatrix, node.colorMatrixMode, {1, 1, 1, 1}, opaque);
    shader::ColorMatrixUniforms uniforms = {};
    for (size_t column = 0; column < 5; ++column) {
        uniforms.columns[column] =
            simd_make_float4(draw.columns[column][0], draw.columns[column][1], draw.columns[column][2], draw.columns[column][3]);
    }
    uniforms.color = simd_make_float4(draw.color[0], draw.color[1], draw.color[2], draw.color[3]);
    uniforms.operation = static_cast<uint32_t>(draw.operation);
    // Select the shader precision family supported by the current device.
    const bool half = resources->usesHalfPrecisionShaders();
    if (inPlace) {
        id<MTLRenderPipelineState> pipeline = resources->fullScreenPipeline(
            half ? shaderFunction::colorMatrixInPlaceHalfFragment : shaderFunction::colorMatrixInPlaceFragment,
            ipr::metal::texture(input.surface).pixelFormat);
        if (!pipeline) {
            return std::nullopt;
        }
        encodeFullScreenPass({.pipeline = pipeline, .target = ipr::metal::texture(input.surface), .textures = {}, .sampler = resources->sampler(false),
                                 .uniforms = &uniforms, .uniformsLength = sizeof(uniforms), .loadsTarget = true},
            context.fullScreenQuadBuffer, context.currentCommandBuffer, context.frameMetrics.get());
        return FilterOutput{input.surface, ipr::colorEncoding()};
    }
    // The generic fallback: the node drawn into a surface
    // of its own over its input.
    id<MTLTexture> texture = encodeColorFilterPass(
        context, input, half ? shaderFunction::colorMatrixHalfFragment : shaderFunction::colorMatrixFragment, uniforms);
    if (!texture) {
        return std::nullopt;
    }
    return FilterOutput{context.surface(texture), ipr::colorEncoding()};
}

} // namespace ipr::metal
