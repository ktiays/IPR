//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ShaderTypes.h"
#include "SDFElement.h"
#include "CompositeCoverage.h"
#include "GaussianMath.h"

using namespace metal;
using namespace ipr::shader;

struct SDFElementOut {
    float4 position [[position]];
    float2 coordinate;
};

namespace {

struct HighlightLightSpec {
    half height;
    half cosineSpread;
    half bias;
    half2 direction;
    bool usesStepCurvature;
};

struct NormalizedSDFField {
    half2 gradient;
    float depth;
    float derivativeWidth;
    bool valid;
};

static inline float4 sampleElementTexel(SDFElementOut in, constant SDFElementUniforms &u) {
    return sdfElementTexel(
        in.coordinate,
        u.halfSize,
        u.radii,
        u.blend,
        u.perCorner != 0,
        u.ovalization,
        u.gradientMatrix,
        u.box != 0
    );
}

static inline float4 sampleEffectField(
    SDFFieldInput field,
    texture2d<float, access::sample> surface,
    sampler fieldSampler,
    float2 pixel
) {
    return field.present != 0 ? sdfFieldTexel(field, surface, fieldSampler, pixel) : float4(0.0f);
}

static inline NormalizedSDFField unpackHighlightField(float4 texel, float effectOffset, bool normalizeDistance) {
    const half4 field = half4(texel);
    const float lenSq = dot(texel.yz, texel.yz);
    const bool valid = texel.w > 0.5f && lenSq > 1e-8f;
    const float invLength = valid ? rsqrt(lenSq) : 0.0f;
    const half2 unitGradient = field.yz * half(invLength);
    const float rawDepth = -(float(field.x) + effectOffset);
    const float depth = (normalizeDistance ? invLength : 1.0f) * rawDepth;
    return NormalizedSDFField{unitGradient, depth, max(fwidth(depth), 1e-4f), valid};
}

static inline half evaluateHighlightLobe(NormalizedSDFField surface, HighlightLightSpec light, half curvature) {
    if (surface.depth <= -surface.derivativeWidth || light.height <= 1e-4h) {
        return 0.0h;
    }
    const float t = saturate(surface.depth / float(light.height));
    const float radial = light.usesStepCurvature
        ? mix(t < 1.0f ? 1.0f : 0.0f, 1.0f - t, float(curvature))
        : (1.0f - t);
    const float edgeEnvelope =
        saturate(surface.depth / surface.derivativeWidth + 0.5f) *
        saturate((float(light.height) - surface.depth) / surface.derivativeWidth + 0.5f);
    const half angular = saturate(
        (dot(light.direction, surface.gradient) - light.cosineSpread) / max(half(1.0h - light.cosineSpread), 1e-4h)
    );
    return half(radial * edgeEnvelope * float(angular));
}

// Schlick's bias function: lobe / (bias * (1 - lobe) + 1), where bias = 1 / amount - 2.
static inline half applyHighlightBias(half lobe, half bias) {
    const half denominator = max(half((1.0f - float(lobe)) * float(bias) + 1.0f), 1e-4h);
    return lobe / denominator;
}

static inline float4 evaluateGlassDisplacement(float4 texel, constant SDFGlassDisplacementUniforms &u) {
    constexpr float kFlatDiagonalInset = 1.0f - kInverseSqrt2;
    const half4 field = half4(texel);
    const half4 params = half4(u.parameters);
    const float height = max(float(params.x), 1e-4f);
    const float curvature = float(params.y);
    const float depth = float(-half(field.x + params.z));
    const float maskDistance = depth - float(params.w);
    const float width = max(fwidth(maskDistance), 1e-4f);
    const float coverage = saturate(maskDistance / width + 0.5f) * float(field.w);

    const float t = saturate(depth / height);
    const float circularProfile = sqrt(max(0.0f, 1.0f - (1.0f - t) * (1.0f - t)));
    const float flatProfile = 1.0f - (t < 1.0f ? kFlatDiagonalInset : 0.0f);
    const float magnitude = mix(flatProfile, circularProfile, curvature);

    const half2 rot = half2(u.rotation);
    const half2 rotatedGrad = half2(
        dot(field.yz, half2(rot.x, -rot.y)),
        dot(field.yz, half2(rot.y, rot.x))
    );
    const half2 displacement =
        rotatedGrad * half(1.0f - magnitude) * half(saturate((height - depth) / width + 0.5f));
    return float4(float2(displacement), coverage, 1.0f);
}

static inline float4 evaluateKeyFillHighlight(float4 texel, constant SDFKeyFillHighlightUniforms &u) {
    const NormalizedSDFField surface = unpackHighlightField(texel, u.effectOffset, u.normalizesDistance != 0);
    if (!surface.valid) {
        discard_fragment();
    }
    const half curvature = half(u.curvature);
    const HighlightLightSpec light0 = {half(u.first.x), half(u.first.y), half(u.first.z), half2(u.firstDirection), true};
    const HighlightLightSpec light1 = {half(u.second.x), half(u.second.y), half(u.second.z), half2(u.secondDirection), true};

    const half lobe0 = evaluateHighlightLobe(surface, light0, curvature);
    const half lobe1 = evaluateHighlightLobe(surface, light1, curvature);
    if (half(lobe0 + lobe1) < 1e-4h) {
        discard_fragment();
    }
    return float4(
        applyHighlightBias(lobe0, light0.bias) * half4(u.firstColor) +
        applyHighlightBias(lobe1, light1.bias) * half4(u.secondColor)
    );
}

static inline float4 evaluateDiffuseKeyFillHighlight(float4 texel, constant SDFDiffuseKeyFillHighlightUniforms &u) {
    const NormalizedSDFField surface = unpackHighlightField(texel, u.effectOffset, u.normalizesDistance != 0);
    if (!surface.valid) {
        discard_fragment();
    }
    const half curvature = half(u.curvature);
    const half2 keyDir = half2(u.keyDirection);

    const HighlightLightSpec keySpec = {half(u.key.x), half(u.key.y), half(u.key.z), keyDir, true};
    const HighlightLightSpec fillSpec = {half(u.fill.x), half(u.fill.y), half(u.fill.z), -keyDir, true};
    const HighlightLightSpec diffKeySpec = {half(u.diffuseKey.x), half(u.diffuseKey.y), half(u.diffuseKey.z), keyDir, false};
    const HighlightLightSpec diffFillSpec = {half(u.diffuseFill.x), half(u.diffuseFill.y), half(u.diffuseFill.z), -keyDir, false};

    const half keyLobe = evaluateHighlightLobe(surface, keySpec, curvature);
    const half fillLobe = evaluateHighlightLobe(surface, fillSpec, curvature);
    const half diffKeyLobe = evaluateHighlightLobe(surface, diffKeySpec, curvature);
    const half diffFillLobe = evaluateHighlightLobe(surface, diffFillSpec, curvature);
    if (half(keyLobe + fillLobe + diffKeyLobe + diffFillLobe) < 1e-4h) {
        discard_fragment();
    }
    const half keyResponse = applyHighlightBias(keyLobe, keySpec.bias) + applyHighlightBias(diffKeyLobe, diffKeySpec.bias);
    const half fillResponse = applyHighlightBias(fillLobe, fillSpec.bias) + applyHighlightBias(diffFillLobe, diffFillSpec.bias);
    return float4(keyResponse * half4(u.keyColor) + fillResponse * half4(u.fillColor));
}

static inline float4 evaluateSDFVisualization(float4 texel, constant SDFVisualizationUniforms &u) {
    const half4 field = half4(texel);
    const half distance = field.x + half(u.effectOffset);
    const half band = half(fract(abs(float(distance)) * u.frequency) * 0.5f + 0.5f);
    const half2 gradRGB = field.yz * 0.5h + 0.5h;
    return float4(float2(gradRGB * band), distance < 0.0h ? 0.5f : 1.0f, 1.0f);
}

static inline float2 compositeEffectPixel(VertexOut in, float2 inputSize) {
    const float2 frac = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    return mix(in.atlasRect.xy, in.atlasRect.zw, frac) * inputSize;
}

} // namespace

vertex SDFElementOut sdfElementVertex(
    uint vertexID [[vertex_id]],
    constant SDFElementVertex *vertices [[buffer(0)]],
    constant SDFElementUniforms &u [[buffer(1)]]
) {
    const SDFElementVertex v = vertices[vertexID];
    SDFElementOut out;
    out.position = float4(
        v.position.x / u.targetSize.x * 2.0f - 1.0f,
        1.0f - v.position.y / u.targetSize.y * 2.0f,
        0.0f,
        1.0f
    );
    out.coordinate = v.coordinate;
    return out;
}

fragment float4 sdfElementWriteFragment(
    SDFElementOut in [[stage_in]],
    constant SDFElementUniforms &u [[buffer(0)]]
) {
    return sampleElementTexel(in, u);
}

fragment float4 sdfElementUnionFragment(
    SDFElementOut in [[stage_in]],
    float4 destination [[color(0)]],
    constant SDFElementUniforms &u [[buffer(0)]]
) {
    return sdfUnion(sampleElementTexel(in, u), destination, u.smoothness);
}

fragment float4 sdfElementSubtractionFragment(
    SDFElementOut in [[stage_in]],
    float4 destination [[color(0)]],
    constant SDFElementUniforms &u [[buffer(0)]]
) {
    return sdfSubtraction(sampleElementTexel(in, u), destination, u.smoothness);
}

fragment float4 sdfElementUnionTextureFragment(
    SDFElementOut in [[stage_in]],
    texture2d<float, access::read> destination [[texture(0)]],
    constant SDFElementUniforms &u [[buffer(0)]]
) {
    return sdfUnion(sampleElementTexel(in, u), destination.read(uint2(in.position.xy)), u.smoothness);
}

fragment float4 sdfElementSubtractionTextureFragment(
    SDFElementOut in [[stage_in]],
    texture2d<float, access::read> destination [[texture(0)]],
    constant SDFElementUniforms &u [[buffer(0)]]
) {
    return sdfSubtraction(sampleElementTexel(in, u), destination.read(uint2(in.position.xy)), u.smoothness);
}

fragment float4 sdfFieldCopyFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::read> field [[texture(0)]]
) {
    return field.read(uint2(in.position.xy));
}

fragment float4 sdfGlassDisplacementFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> surface [[texture(0)]],
    sampler fieldSampler [[sampler(0)]],
    constant SDFGlassDisplacementUniforms &u [[buffer(0)]]
) {
    return evaluateGlassDisplacement(sampleEffectField(u.field, surface, fieldSampler, in.position.xy), u);
}

fragment float4 sdfGlassDisplacementFragmentComposite(
    VertexOut in [[stage_in]],
    texture2d<float, access::sample> surface [[texture(0)]],
    sampler fieldSampler [[sampler(0)]],
    constant RoundedClipData *clips [[buffer(0)]],
    constant SDFGlassDisplacementUniforms &u [[buffer(1)]],
    constant float2 &inputSize [[buffer(2)]]
) {
    const float coverage = compositeCoverage(in, clips);
    const float4 color =
        evaluateGlassDisplacement(sampleEffectField(u.field, surface, fieldSampler, compositeEffectPixel(in, inputSize)), u);
    return color * (float4(in.tint.rgb, 1.0f) * coverage);
}

fragment float4 sdfKeyFillHighlightFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> surface [[texture(0)]],
    sampler fieldSampler [[sampler(0)]],
    constant SDFKeyFillHighlightUniforms &u [[buffer(0)]]
) {
    return evaluateKeyFillHighlight(sampleEffectField(u.field, surface, fieldSampler, in.position.xy), u);
}

fragment float4 sdfKeyFillHighlightFragmentComposite(
    VertexOut in [[stage_in]],
    texture2d<float, access::sample> surface [[texture(0)]],
    sampler fieldSampler [[sampler(0)]],
    constant RoundedClipData *clips [[buffer(0)]],
    constant SDFKeyFillHighlightUniforms &u [[buffer(1)]],
    constant float2 &inputSize [[buffer(2)]]
) {
    const float coverage = compositeCoverage(in, clips);
    const float4 color =
        evaluateKeyFillHighlight(sampleEffectField(u.field, surface, fieldSampler, compositeEffectPixel(in, inputSize)), u);
    return color * (float4(in.tint.rgb, 1.0f) * coverage);
}

fragment float4 sdfDiffuseKeyFillHighlightFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> surface [[texture(0)]],
    sampler fieldSampler [[sampler(0)]],
    constant SDFDiffuseKeyFillHighlightUniforms &u [[buffer(0)]]
) {
    return evaluateDiffuseKeyFillHighlight(sampleEffectField(u.field, surface, fieldSampler, in.position.xy), u);
}

fragment float4 sdfDiffuseKeyFillHighlightFragmentComposite(
    VertexOut in [[stage_in]],
    texture2d<float, access::sample> surface [[texture(0)]],
    sampler fieldSampler [[sampler(0)]],
    constant RoundedClipData *clips [[buffer(0)]],
    constant SDFDiffuseKeyFillHighlightUniforms &u [[buffer(1)]],
    constant float2 &inputSize [[buffer(2)]]
) {
    const float coverage = compositeCoverage(in, clips);
    const float4 color = evaluateDiffuseKeyFillHighlight(
        sampleEffectField(u.field, surface, fieldSampler, compositeEffectPixel(in, inputSize)), u
    );
    return color * (float4(in.tint.rgb, 1.0f) * coverage);
}

fragment float4 sdfVisualizationFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> surface [[texture(0)]],
    sampler fieldSampler [[sampler(0)]],
    constant SDFVisualizationUniforms &u [[buffer(0)]]
) {
    return evaluateSDFVisualization(sampleEffectField(u.field, surface, fieldSampler, in.position.xy), u);
}

fragment float4 sdfVisualizationFragmentComposite(
    VertexOut in [[stage_in]],
    texture2d<float, access::sample> surface [[texture(0)]],
    sampler fieldSampler [[sampler(0)]],
    constant RoundedClipData *clips [[buffer(0)]],
    constant SDFVisualizationUniforms &u [[buffer(1)]],
    constant float2 &inputSize [[buffer(2)]]
) {
    const float coverage = compositeCoverage(in, clips);
    const float4 color =
        evaluateSDFVisualization(sampleEffectField(u.field, surface, fieldSampler, compositeEffectPixel(in, inputSize)), u);
    return color * (float4(in.tint.rgb, 1.0f) * coverage);
}
