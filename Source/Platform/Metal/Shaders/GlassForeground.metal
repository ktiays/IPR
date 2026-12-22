//
//  Created by ktiays on 2026/9/19.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ShaderTypes.h"
#include "SDFElement.h"
#include "GlassDraw.h"

using namespace metal;
using namespace ipr::shader;

struct GlassForegroundParams {
    float4 uvMatrix;
    float4 refraction;
    float4 dispersion;
    float4 directions;
    float4 edgeFade;
};

namespace {

constant float kEps = 1e-6f;

static inline float2 rotate2D(float2 v, float2 cs) {
    return float2(cs.x * v.x - cs.y * v.y, cs.y * v.x + cs.x * v.y);
}

static inline float2 projectNormalToUV(float2 normal, float4 uvMatrix) {
    return float2(dot(uvMatrix.xy, normal), dot(uvMatrix.zw, normal));
}

static inline float2 dispersionAxisUV(float2 normal, float2 dirCS, float4 uvMatrix) {
    const float2 tangent = float2(-normal.y, normal.x);
    return projectNormalToUV(tangent * dirCS.x + normal * dirCS.y, uvMatrix);
}

// Quarter-circle optical bevel profile:
//   p(u) = 1 - sqrt(1 - (1 - u)^2) = 1 - sqrt(u * (2 - u)), u = clamp((depth - offset) / height, 0, 1).
static inline float bevelDisplacement(float depth, float offset, float amount, float height) {
    if (amount == 0.0f) {
        return 0.0f;
    }
    const float effectiveDepth = depth - offset;
    if (height <= 0.0f) {
        return effectiveDepth <= 0.0f ? amount : 0.0f;
    }
    const float u = saturate(effectiveDepth / height);
    return amount * (1.0f - sqrt(max(0.0f, u * (2.0f - u))));
}

static inline float4 sampleForegroundSource(
    texture2d<float, access::sample> source,
    sampler smp,
    float2 position,
    constant GlassDrawUniforms &draw
) {
    const float2 uv = position * draw.sourceTextureMap.xy + draw.sourceTextureMap.zw;
    return source.sample(smp, clamp(uv, draw.sourceClamp.xy, draw.sourceClamp.zw));
}

// 5-tap smooth RGB spectral integration returning straight RGB + mean alpha.
static inline float4 sampleForegroundDispersion(
    texture2d<float, access::sample> source,
    sampler smp,
    float2 center,
    float2 offset,
    constant GlassDrawUniforms &draw
) {
    if (dot(offset, offset) < 1e-12f) {
        const float4 s = sampleForegroundSource(source, smp, center, draw);
        return float4(s.rgb / max(s.a, kEps), s.a);
    }
    const float taps[5] = {-1.0f, -0.5f, 0.0f, 0.5f, 1.0f};
    const float3 weights[5] = {
        float3(0.00f, 0.00f, 0.65f),
        float3(0.00f, 0.25f, 0.35f),
        float3(0.00f, 0.50f, 0.00f),
        float3(0.35f, 0.25f, 0.00f),
        float3(0.65f, 0.00f, 0.00f),
    };
    float3 accumRGB = float3(0.0f);
    float accumAlpha = 0.0f;
    for (int i = 0; i < 5; ++i) {
        const float4 s = sampleForegroundSource(source, smp, center + taps[i] * offset, draw);
        accumRGB += (s.rgb / max(s.a, kEps)) * weights[i];
        accumAlpha += s.a;
    }
    return float4(accumRGB, accumAlpha * 0.2f);
}

static inline float4 shadeGlassForeground(
    float2 sourcePoint,
    float4 shapeField,
    texture2d<float, access::sample> source,
    sampler smp,
    constant GlassForegroundParams &p,
    constant GlassDrawUniforms &draw
) {
    const float d = shapeField.x;
    const float derivativeWidth = fwidth(d);
    const float shapeWeight = shapeField.w;
    if (shapeWeight < 0.001f) {
        return float4(0.0f);
    }
    const float coverage = saturate(0.5f - d / max(derivativeWidth, 1e-4f)) * shapeWeight;
    const float depth = -d;
    const float2 normal = shapeField.yz;

    const float2 refractionAxis = projectNormalToUV(rotate2D(normal, p.directions.xy), p.uvMatrix);
    const float refractionMagnitude = bevelDisplacement(depth, p.refraction.z, p.refraction.x, p.refraction.y);
    const float2 refractedCenter = sourcePoint + refractionMagnitude * refractionAxis;

    const float2 dispersionAxis = dispersionAxisUV(normal, p.directions.zw, p.uvMatrix);
    const float dispersionMagnitude = bevelDisplacement(depth, p.dispersion.z, p.dispersion.x, p.dispersion.y);
    const float2 dispersionOffset = dispersionMagnitude * dispersionAxis;

    const float4 dispersed = sampleForegroundDispersion(source, smp, refractedCenter, dispersionOffset, draw);
    const float alpha = coverage * dispersed.a;
    const float4 premultiplied = float4(dispersed.rgb * (alpha * draw.edrScale), alpha);

    const float edgeSpan = p.edgeFade.y - p.edgeFade.x;
    const float edgeRamp = abs(edgeSpan) > kEps ? saturate((d - p.edgeFade.x) / edgeSpan) : (d >= p.edgeFade.x ? 1.0f : 0.0f);
    const float edgeMaskOpacity = mix(p.edgeFade.z, p.edgeFade.w, edgeRamp);
    return (1.0f - edgeMaskOpacity) * premultiplied;
}

} // namespace

fragment float4 glassForegroundTextureFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> source [[texture(0)]],
    texture2d<float, access::sample> shape [[texture(1)]],
    sampler sourceSampler [[sampler(0)]],
    sampler shapeSampler [[sampler(1)]],
    constant GlassForegroundParams &p [[buffer(0)]],
    constant GlassDrawUniforms &draw [[buffer(1)]]
) {
    const float2 position = in.position.xy;
    if (!glassInsideQuad(position, draw)) {
        discard_fragment();
    }
    const float2 shapeUV = position * draw.shapeMap.xy + draw.shapeMap.zw;
    const float4 field = shape.sample(shapeSampler, clamp(shapeUV, draw.shapeClamp.xy, draw.shapeClamp.zw));
    return shadeGlassForeground(glassSourcePoint(position, draw), field, source, sourceSampler, p, draw);
}

fragment float4 glassForegroundSDFFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> source [[texture(0)]],
    sampler sourceSampler [[sampler(0)]],
    constant GlassForegroundParams &p [[buffer(0)]],
    constant GlassDrawUniforms &draw [[buffer(1)]]
) {
    const float2 position = in.position.xy;
    const float2 sdfPoint = glassSDFPoint(position, draw);
    const GlassPartRegion part = glassPartRegion(sdfPoint, draw);
    const float4 field = glassElement<float>(sdfPoint, part.useBox, part.perCorner, draw.field);
    return shadeGlassForeground(glassSourcePoint(position, draw), field, source, sourceSampler, p, draw);
}
