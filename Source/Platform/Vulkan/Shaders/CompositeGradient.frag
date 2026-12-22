//
//  Created by ktiays on 2026/11/17.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450
#extension GL_GOOGLE_include_directive : require

#include "Common.glsl"
#include "RoundedClipCoverage.glsl"
#include "Sampling.glsl"
#include "CompositeCommon.glsl"

layout(set = 1, binding = 0) uniform sampler2D sourceTexture;
layout(set = 1, binding = 1) uniform sampler2D noiseTexture;

layout(std430, set = 1, binding = 2) readonly buffer GradientDrawBuffer {
    vec4 coordinates;
    uint function;
    float noiseScale;
    uint padding0;
    uint padding1;
} gradient;

layout(location = 0) flat in vec4 vAtlasRect;
layout(location = 1) flat in vec4 vSampleRect;
layout(location = 2) flat in vec4 vPixelMap;
layout(location = 3) flat in vec4 vEdgeCoverage;
layout(location = 4) flat in vec4 vTint;
layout(location = 5) flat in vec2 vLocalSize;
layout(location = 6) flat in float vOpacity;
layout(location = 7) flat in uint vClipOffset;
layout(location = 8) flat in uint vClipCount;

layout(location = 0) out vec4 outColor;

const uint kGradientRadial = 1u;
const uint kGradientConic = 2u;
const float kHalfPi = 1.57079632679;
const float kInverseTwoPi = 0.15915494309;

void main() {
    vec2 t = (gl_FragCoord.xy - vPixelMap.xy) * vPixelMap.zw;
    vec2 unit = mix(vAtlasRect.xy, vAtlasRect.zw, t);
    vec4 c = gradient.coordinates;
    float x = dot(unit - c.xy, c.zw);
    if (gradient.function == kGradientRadial) {
        vec2 point = mix(c.xy, c.zw, unit);
        x = sqrt(dot(point, point) + 1e-6);
    } else if (gradient.function == kGradientConic) {
        float a = mix(-1.0, 1.0, unit.x) - c.z;
        float b = mix(1.0, -1.0, unit.y) + c.w;
        vec2 point = vec2(c.x * a - c.y * b, c.y * a + c.x * b);
        float angle = (point.x == 0.0) ? ((point.y < 0.0) ? -kHalfPi : kHalfPi) : atan(point.y, point.x);
        x = 0.5 - angle * kInverseTwoPi;
    }
    vec4 sampled = textureLod(sourceTexture, vec2(x, 0.5), 0.0);
    float coverage = 1.0;
    if (vClipCount > 0u || any(greaterThanEqual(vEdgeCoverage, vec4(0.0)))) {
        coverage = evaluateCompositeCoverage(
            kCompositeGeneral,
            t,
            vLocalSize,
            vEdgeCoverage,
            vClipOffset,
            vClipCount
        );
    }
    vec4 result = sampled * (compositeDrawColor(vTint, vOpacity) * coverage);
    if (gradient.noiseScale != 0.0) {
        uvec2 pixel = uvec2(gl_FragCoord.xy);
        vec4 n = (texelFetch(noiseTexture, ivec2(pixel & uvec2(31u)), 0) - vec4(0.5)) * gradient.noiseScale;
        vec3 rgb = n.rgb * result.a + result.rgb;
        float alpha = saturate(((result.a > 0.0 && result.a < 1.0) ? n.a : 0.0) + result.a);
        bool inSDR = all(greaterThanEqual(result.rgb, vec3(0.0))) && all(lessThanEqual(result.rgb, vec3(result.a)));
        result = vec4(inSDR ? clamp(rgb, vec3(0.0), vec3(alpha)) : max(rgb, vec3(0.0)), alpha);
    }
    outColor = result;
}
