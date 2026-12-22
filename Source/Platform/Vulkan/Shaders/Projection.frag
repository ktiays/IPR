//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450
#extension GL_GOOGLE_include_directive : require

#include "Common.glsl"
#include "RoundedClipCoverage.glsl"
#include "Sampling.glsl"

layout(std430, set = 1, binding = 0) readonly buffer ProjectionParametersBuffer {
    uint roundedClipCount;
    uint padding0;
    uint padding1;
    uint padding2;
    vec4 inverseX;
    vec4 inverseY;
    vec4 inverseW;
    vec4 sourceFrame;
    vec4 atlasRect;
    vec4 sampleRect;
    vec4 clipRect;
    vec2 drawableSize;
    vec2 trailing;
} u;

layout(set = 1, binding = 1) uniform sampler2D sourceTexture;

layout(location = 0) out vec4 outColor;

bool isFiniteFloat(float value) {
    return (floatBitsToUint(value) & 0x7f800000u) != 0x7f800000u;
}

bool isFiniteVec2(vec2 value) {
    return isFiniteFloat(value.x) && isFiniteFloat(value.y);
}

bool projectSample(vec2 p, out vec2 uv) {
    vec3 pixel = vec3(p, 1.0);
    float w = dot(u.inverseW.xyz, pixel);
    vec2 local = vec2(dot(u.inverseX.xyz, pixel), dot(u.inverseY.xyz, pixel)) / w;
    uv = mix(u.atlasRect.xy, u.atlasRect.zw, (local - u.sourceFrame.xy) / (u.sourceFrame.zw - u.sourceFrame.xy));
    if (!isFiniteVec2(uv)) {
        uv = u.atlasRect.xy;
    }
    return w > 0.0 && w <= 1e6 && isFiniteVec2(local) &&
        all(lessThan(p, u.drawableSize)) &&
        all(greaterThanEqual(p, u.clipRect.xy)) &&
        all(lessThan(p, u.clipRect.zw)) &&
        all(greaterThanEqual(local, u.sourceFrame.xy)) &&
        all(lessThan(local, u.sourceFrame.zw));
}

void main() {
    vec2 uv;
    bool valid = projectSample(gl_FragCoord.xy, uv);
    vec2 dx = dFdx(uv);
    vec2 dy = dFdy(uv);
    uv = clampUVToSampleRect(uv, u.sampleRect, vec2(textureSize(sourceTexture, 0)));
    vec4 value = textureGrad(sourceTexture, uv, dx, dy);
    vec3 pixel = vec3(gl_FragCoord.xy, 1.0);
    float divisor = dot(u.inverseW.xyz, pixel);
    vec2 local = vec2(dot(u.inverseX.xyz, pixel), dot(u.inverseY.xyz, pixel)) / divisor - u.sourceFrame.xy;
    vec2 extent = u.sourceFrame.zw - u.sourceFrame.xy;
    local = isFiniteVec2(local) ? clamp(local, -extent, 2.0 * extent) : vec2(0.0);
    float coverage = roundedClipCoverage(local, 0u, u.roundedClipCount);
    outColor = valid ? (value * coverage) : vec4(0.0);
}
