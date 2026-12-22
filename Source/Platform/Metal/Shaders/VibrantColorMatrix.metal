//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ShaderTypes.h"
#include "RoundedClipCoverage.h"

using namespace metal;
using namespace ipr::shader;

static inline float4 vibrantColor(
    float4 d, float2 position, texture2d<float, access::sample> coverage,
    sampler textureSampler, constant VibrantColorMatrixUniforms &u
) {
    const float divisionFloor = 1e-6;
    // Lower clamp floor preserves negative extended-sRGB headroom needed by Display P3 / wide-gamut primaries.
    const float extendedGamutFloor = -0.75;
    float3 straight = d.rgb / max(d.a, divisionFloor);
    float4 source = float4(straight, d.a);
    float4 mapped = float4(dot(u.red, source), dot(u.green, source), dot(u.blue, source), dot(u.alpha, source)) + u.bias;
    float alpha = saturate(mapped.a);
    float sourceAlpha = 1.0;
    if (u.hasCoverage != 0) {
        float2 local = (position - u.coverageFrameMin) / (u.coverageFrameMax - u.coverageFrameMin);
        bool inside = all(local >= 0.0) && all(local < 1.0);
        float2 size = float2(coverage.get_width(), coverage.get_height());
        float2 uv = mix(u.coverageAtlasRect.xy, u.coverageAtlasRect.zw, clamp(local, 0.0, 1.0));
        sourceAlpha = inside ? coverage.sample(textureSampler, clampUVToSampleRect(uv, u.coverageSampleRect, size)).a : 0.0;
    }
    float4 r = float4(mapped.rgb * alpha, alpha) * sourceAlpha;
    if (u.clampLimit > 0.0) {
        if (u.preservesHue != 0) {
            float4 unpremultiplied = float4(r.rgb / max(r.a, divisionFloor), r.a);
            float peak = max(max(unpremultiplied.x, unpremultiplied.y), unpremultiplied.z);
            if (peak > u.clampLimit) {
                unpremultiplied.rgb = (u.clampLimit / peak) * unpremultiplied.rgb;
            }
            unpremultiplied.rgb *= r.a;
            r = unpremultiplied;
        } else {
            r.rgb /= max(r.a, divisionFloor);
            r.rgb = clamp(r.rgb, extendedGamutFloor, u.clampLimit) * r.a;
        }
    }
    return r;
}

fragment float4 vibrantColorMatrixFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> input [[texture(0)]],
    texture2d<float, access::sample> coverage [[texture(1)]],
    sampler textureSampler [[sampler(0)]],
    constant VibrantColorMatrixUniforms &u [[buffer(0)]]
) {
    float4 color = sampleInput(input, textureSampler, u.input, in.position.xy);
    return vibrantColor(color, in.position.xy, coverage, textureSampler, u);
}

fragment float4 vibrantColorMatrixCompositeFragment(
    FullScreenVertexOut in [[stage_in]],
    float4 destination [[color(0)]],
    texture2d<float, access::sample> coverage [[texture(1)]],
    sampler textureSampler [[sampler(0)]],
    constant VibrantColorMatrixUniforms &u [[buffer(0)]],
    constant float4 &placement [[buffer(1)]],
    constant RoundedClipData *clips [[buffer(2)]]
) {
    float clipCoverage = roundedClipCoverage(in.position.xy, clips, uint(placement.w));
    float4 color = vibrantColor(destination, in.position.xy - placement.xy, coverage, textureSampler, u);
    color = saturate(color) * (placement.z * clipCoverage);
    return color + destination * (1.0 - color.a);
}
