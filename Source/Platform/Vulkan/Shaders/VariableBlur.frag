//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450
#extension GL_GOOGLE_include_directive : require

#include "Common.glsl"
#include "Sampling.glsl"

layout(set = 0, binding = 0) uniform sampler2D chain;
layout(set = 0, binding = 1) uniform sampler2D mask;
layout(set = 0, binding = 2) uniform sampler2D fillMask;

layout(std430, set = 0, binding = 3) readonly buffer VariableBlurUniformBuffer {
    vec4 maskAtlasRect;
    vec4 maskSampleRect;
    vec2 maskFrameMin;
    vec2 maskFrameMax;
    vec4 fillMaskAtlasRect;
    vec4 fillMaskSampleRect;
    vec2 fillMaskFrameMin;
    vec2 fillMaskFrameMax;
    vec2 inputFrameMin;
    vec2 inputFrameMax;
    vec2 chainOrigin;
    vec2 chainSize;
    vec2 tap;
    vec2 drawableSize;
    float maxBlur;
    float fillRadius;
    float darkenOpacity;
    float lightenOpacity;
    float normalOpacity;
    int hasMask;
    int hasFillMask;
    int drawsFill;
    int normalizesEdges;
    int fade;
    int padding0;
    int padding1;
} u;

layout(location = 0) out vec4 outColor;

float evaluateMaskCoverage(
    sampler2D coverageTex,
    vec2 pixel,
    vec4 atlasRect,
    vec4 sampleRect,
    vec2 frameMin,
    vec2 frameMax,
    bool enabled
) {
    if (!enabled) {
        return 1.0;
    }
    if (any(lessThanEqual(frameMax, frameMin))) {
        return 0.0;
    }
    vec2 local = (pixel - frameMin) / (frameMax - frameMin);
    if (any(lessThan(local, vec2(0.0))) || any(greaterThanEqual(local, vec2(1.0)))) {
        return 0.0;
    }
    vec2 size = vec2(textureSize(coverageTex, 0));
    vec2 uv = mix(atlasRect.xy, atlasRect.zw, local);
    return saturate(textureLod(coverageTex, clampUVToSampleRect(uv, sampleRect, size), 0.0).a);
}

float blurSigmaToLod(float sigma) {
    if (sigma <= 0.0) {
        return 0.0;
    }
    return 0.5 * log2(1.0 + (12.0 / 11.0) * sigma * sigma);
}

void main() {
    vec2 pixel = gl_FragCoord.xy;
    if (any(lessThan(pixel, u.inputFrameMin)) || any(greaterThanEqual(pixel, u.inputFrameMax))) {
        outColor = vec4(0.0);
        return;
    }
    float amount = evaluateMaskCoverage(
        mask,
        pixel,
        u.maskAtlasRect,
        u.maskSampleRect,
        u.maskFrameMin,
        u.maskFrameMax,
        u.hasMask != 0
    );
    float sigma = u.maxBlur * amount;
    float lod = blurSigmaToLod(sigma);
    vec2 uv = (pixel + u.chainOrigin) / u.chainSize;
    vec4 blur = textureLod(chain, uv, lod);
    if (u.normalizesEdges != 0) {
        blur = vec4(blur.rgb / max(0.001, blur.a), 1.0);
    }
    if (u.drawsFill != 0) {
        float fillLod = blurSigmaToLod(u.fillRadius);
        vec4 fillSample = textureLod(chain, uv, fillLod);
        vec3 fillColor = fillSample.rgb / max(fillSample.a, 1e-6);
        vec3 baseColor = blur.rgb / max(blur.a, 1e-6);
        float fillWeight = evaluateMaskCoverage(
            fillMask,
            pixel,
            u.fillMaskAtlasRect,
            u.fillMaskSampleRect,
            u.fillMaskFrameMin,
            u.fillMaskFrameMax,
            u.hasFillMask != 0
        );
        float darken = fillWeight * u.darkenOpacity;
        float lighten = fillWeight * u.lightenOpacity;
        vec3 blended = darken * min(baseColor, fillColor) +
            lighten * max(baseColor, fillColor) +
            (1.0 - darken - lighten) * baseColor;
        blended = mix(blended, fillColor, fillWeight * u.normalOpacity);
        blur = vec4(blended * blur.a, blur.a);
    }
    if (u.fade != 0) {
        blur *= smoothstep(0.0, 0.25, sigma);
    }
    outColor = blur;
}
