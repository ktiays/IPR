//
//  Created by ktiays on 2026/12/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450
#extension GL_GOOGLE_include_directive : require

#include "Common.glsl"
#include "Sampling.glsl"
#include "RoundedClipCoverage.glsl"

layout(input_attachment_index = 0, set = 0, binding = 1) uniform subpassInput inDestination;
layout(set = 0, binding = 2) uniform sampler2D coverageTexture;

layout(std430, set = 0, binding = 3) readonly buffer VibrantCompositeBuffer {
    vec4 coverageAtlasRect;
    vec4 coverageSampleRect;
    vec2 coverageFrameMin;
    vec2 coverageFrameMax;
    vec4 red;
    vec4 green;
    vec4 blue;
    vec4 alpha;
    vec4 bias;
    vec4 placement;
    float clampLimit;
    int preservesHue;
    int hasCoverage;
    uint clipCount;
} vibrant;

layout(location = 0) out vec4 outColor;

vec4 vibrantColor(vec4 d, vec2 position) {
    const float divisionFloor = 1e-6;
    vec3 straight = d.rgb / max(d.a, divisionFloor);
    vec4 source = vec4(straight, d.a);
    vec4 mapped = vec4(
        dot(vibrant.red, source),
        dot(vibrant.green, source),
        dot(vibrant.blue, source),
        dot(vibrant.alpha, source)
    ) + vibrant.bias;
    float alpha = saturate(mapped.a);
    float sourceAlpha = 1.0;
    if (vibrant.hasCoverage != 0) {
        vec2 local = (position - vibrant.coverageFrameMin) / (vibrant.coverageFrameMax - vibrant.coverageFrameMin);
        bool inside = all(greaterThanEqual(local, vec2(0.0))) && all(lessThan(local, vec2(1.0)));
        vec2 size = vec2(textureSize(coverageTexture, 0));
        vec2 uv = mix(vibrant.coverageAtlasRect.xy, vibrant.coverageAtlasRect.zw, clamp(local, vec2(0.0), vec2(1.0)));
        float coverage = textureLod(
            coverageTexture,
            clampUVToSampleRect(uv, vibrant.coverageSampleRect, size),
            0.0
        ).a;
        sourceAlpha = inside ? coverage : 0.0;
    }
    vec4 r = vec4(mapped.rgb * alpha, alpha) * sourceAlpha;
    if (vibrant.clampLimit > 0.0) {
        if (vibrant.preservesHue != 0) {
            vec3 rgb = r.rgb / max(r.a, divisionFloor);
            float peak = max(max(rgb.x, rgb.y), rgb.z);
            if (peak > vibrant.clampLimit) {
                rgb = (vibrant.clampLimit / peak) * rgb;
            }
            r = vec4(rgb * r.a, r.a);
        } else {
            vec3 rgb = r.rgb / max(r.a, divisionFloor);
            // Preserve negative extended-sRGB headroom for wide-gamut primaries.
            r = vec4(clamp(rgb, vec3(-0.75), vec3(vibrant.clampLimit)) * r.a, r.a);
        }
    }
    return r;
}

void main() {
    float clipCoverage = roundedClipCoverage(gl_FragCoord.xy, 0u, vibrant.clipCount);
    vec4 destination = subpassLoad(inDestination);
    vec4 color = vibrantColor(destination, gl_FragCoord.xy - vibrant.placement.xy);
    color = saturate(color) * (vibrant.placement.z * clipCoverage);
    outColor = color + destination * (1.0 - color.a);
}
