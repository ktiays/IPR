//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Filters/PointwiseFilter.h"
#include "Metal/Filters/DirectFilterExecution.h"
#include "Metal/Filters/FilterPassEncoding.h"
#include "Metal/ShaderResources.h"
#include "Metal/Shaders/ShaderTypes.h"

namespace ipr::metal {

namespace {

simd_float2 vector(const std::array<float, 2> &value) {
    return simd_make_float2(value[0], value[1]);
}

simd_float4 vector(const std::array<float, 4> &value) {
    return simd_make_float4(value[0], value[1], value[2], value[3]);
}

shader::InputRegion inputRegion(const ipr::rendering::RenderContentRegion &region) {
    return {vector(region.atlasRect), vector(region.sampleRect), vector(region.frameMinPx), vector(region.frameMaxPx)};
}

shader::VibrantColorMatrixUniforms vibrantUniforms(const ipr::rendering::PointwiseFilterDraw &draw) {
    const auto &values = std::get<ipr::rendering::VibrantColorMatrixDraw>(draw.values);
    shader::VibrantColorMatrixUniforms uniforms = {};
    uniforms.input = inputRegion(draw.inputRegion);
    uniforms.red = vector(values.rows[0]);
    uniforms.green = vector(values.rows[1]);
    uniforms.blue = vector(values.rows[2]);
    uniforms.alpha = vector(values.rows[3]);
    uniforms.bias = vector(values.bias);
    uniforms.clampLimit = values.clampLimit;
    uniforms.preservesHue = values.preservesHue ? 1 : 0;
    uniforms.hasCoverage = values.hasCoverage ? 1 : 0;
    uniforms.coverageAtlasRect = vector(draw.secondaryRegion.atlasRect);
    uniforms.coverageSampleRect = vector(draw.secondaryRegion.sampleRect);
    uniforms.coverageFrameMin = vector(draw.secondaryRegion.frameMinPx);
    uniforms.coverageFrameMax = vector(draw.secondaryRegion.frameMaxPx);
    return uniforms;
}

} // namespace

ipr::rendering::SurfaceRef drawPointwiseFilterSurface(const ipr::rendering::PointwiseFilterDraw &draw, RenderContext &context) {
    if (!draw.input || !draw.input->surface) {
        return nullptr;
    }
    id<MTLTexture> input = ipr::metal::texture(draw.input->surface);
    // The second texture: the coverage or the map, or the input where there is none.
    id<MTLTexture> secondary = draw.secondary && draw.secondary->surface ? ipr::metal::texture(draw.secondary->surface) : input;
    namespace values = ipr::rendering;
    std::vector<id<MTLTexture>> textures = {input};
    id<MTLTexture> output = nil;
    if (const auto *threshold = std::get_if<values::AlphaThresholdDraw>(&draw.values)) {
        shader::AlphaThresholdUniforms uniforms = {};
        uniforms.input = inputRegion(draw.inputRegion);
        uniforms.color = vector(threshold->color);
        uniforms.amount = threshold->amount;
        output = encodeColorFilterPass(context, textures, shaderFunction::alphaThresholdFragment, &uniforms, sizeof(uniforms), draw.mipmappedSampling);
    } else if (const auto *smooth = std::get_if<values::AlphaSmoothThresholdDraw>(&draw.values)) {
        shader::AlphaSmoothThresholdUniforms uniforms = {};
        uniforms.input = inputRegion(draw.inputRegion);
        uniforms.color = vector(smooth->color);
        uniforms.start = smooth->start;
        uniforms.inverseRange = smooth->inverseRange;
        uniforms.amount = smooth->amount;
        output = encodeColorFilterPass(context, textures, shaderFunction::alphaSmoothThresholdFragment, &uniforms, sizeof(uniforms), draw.mipmappedSampling);
    } else if (const auto *pair = std::get_if<values::OpacityPairDraw>(&draw.values)) {
        shader::OpacityPairUniforms uniforms = {};
        uniforms.input = inputRegion(draw.inputRegion);
        uniforms.amount = pair->amount;
        uniforms.transparentAmount = pair->transparentAmount;
        output = encodeColorFilterPass(context, textures, shaderFunction::opacityPairFragment, &uniforms, sizeof(uniforms), draw.mipmappedSampling);
    } else if (std::holds_alternative<values::VibrantColorMatrixDraw>(draw.values)) {
        const auto uniforms = vibrantUniforms(draw);
        textures.push_back(secondary);
        output = encodeColorFilterPass(context, textures, shaderFunction::vibrantColorMatrixFragment, &uniforms, sizeof(uniforms), draw.mipmappedSampling);
    } else if (const auto *displacement = std::get_if<values::DisplacementMapDraw>(&draw.values)) {
        shader::DisplacementMapUniforms uniforms = {};
        uniforms.input = inputRegion(draw.inputRegion);
        uniforms.amount = vector(displacement->amount);
        uniforms.hasMap = displacement->hasMap ? 1 : 0;
        uniforms.mapAtlasRect = vector(draw.secondaryRegion.atlasRect);
        uniforms.mapSampleRect = vector(draw.secondaryRegion.sampleRect);
        uniforms.mapFrameMin = vector(draw.secondaryRegion.frameMinPx);
        uniforms.mapFrameMax = vector(draw.secondaryRegion.frameMaxPx);
        textures.push_back(secondary);
        output = encodeColorFilterPass(context, textures, shaderFunction::displacementMapFragment, &uniforms, sizeof(uniforms), draw.mipmappedSampling);
    } else if (const auto *curve = std::get_if<values::LuminanceCurveMapDraw>(&draw.values)) {
        shader::LuminanceCurveMapUniforms uniforms = {};
        uniforms.input = inputRegion(draw.inputRegion);
        uniforms.coefficients = vector(curve->coefficients);
        uniforms.amount = curve->amount;
        output = encodeColorFilterPass(context, textures, shaderFunction::luminanceCurveMapFragment, &uniforms, sizeof(uniforms), draw.mipmappedSampling);
    } else if (const auto *aberration = std::get_if<values::ChromaticAberrationDraw>(&draw.values)) {
        shader::ChromaticAberrationUniforms uniforms = {};
        uniforms.input = inputRegion(draw.inputRegion);
        uniforms.bounds = vector(aberration->bounds);
        uniforms.domain = vector(aberration->domain);
        uniforms.redOffset = vector(aberration->offsets[0]);
        uniforms.greenOffset = vector(aberration->offsets[1]);
        uniforms.blueOffset = vector(aberration->offsets[2]);
        uniforms.extendsEdges = aberration->extendsEdges ? 1 : 0;
        output = encodeColorFilterPass(context, textures, shaderFunction::chromaticAberrationFragment, &uniforms, sizeof(uniforms), draw.mipmappedSampling);
    } else if (const auto *colorMap = std::get_if<values::LuminanceColorMapDraw>(&draw.values)) {
        shader::LuminanceColorMapUniforms uniforms = {};
        uniforms.input = inputRegion(draw.inputRegion);
        uniforms.addColor = vector(colorMap->addColor);
        uniforms.amount = colorMap->amount;
        uniforms.overlayOpacity = colorMap->overlayOpacity;
        uniforms.hasColorMap = colorMap->hasColorMap ? 1 : 0;
        textures.push_back(secondary);
        output = encodeColorFilterPass(context, textures, shaderFunction::luminanceColorMapFragment, &uniforms, sizeof(uniforms), draw.mipmappedSampling);
    }
    return output ? context.surface(output) : nullptr;
}

bool compositeVibrantColorMatrix(const ipr::rendering::PointwiseFilterDraw &draw, const DeferredGroup &group, RenderContext &context) {
    if (!draw.input || !draw.input->surface || !std::holds_alternative<ipr::rendering::VibrantColorMatrixDraw>(draw.values) ||
        !context.shaderResources) {
        return false;
    }
    const auto uniforms = vibrantUniforms(draw);
    // Without coverage nothing is sampled there; the destination being drawn is never bound.
    id<MTLTexture> mask = draw.secondary && draw.secondary->surface ? ipr::metal::texture(draw.secondary->surface)
                                                                    : context.shaderResources->placeholderTexture();
    id<MTLSamplerState> sampler = context.shaderResources->sampler(false);
    if (!encodeBackdropComposition(
            shaderFunction::vibrantColorMatrixCompositeFragment,
            ipr::metal::texture(draw.input->surface),
            group,
            context,
            {mask},
            [mask, sampler, uniforms](id<MTLRenderCommandEncoder> encoder) {
                [encoder setFragmentTexture:mask atIndex:1];
                [encoder setFragmentSamplerState:sampler atIndex:0];
                [encoder setFragmentBytes:&uniforms length:sizeof(uniforms) atIndex:0];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
            }
        )) {
        return false;
    }
    if (context.frameMetrics) {
        context.frameMetrics->compositeDrawCalls += 1;
        context.frameMetrics->compositeInstances += 1;
    }
    return true;
}

std::optional<FilterOutput> PointwiseFilter::apply(const FilterInputs &inputs, RenderContext &context) {
    DirectFilterExecution execution(context);
    return ipr::rendering::drawPointwiseFilter(filter_, inputs, execution, gate_);
}

} // namespace ipr::metal
