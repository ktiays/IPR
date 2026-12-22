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

layout(constant_id = 0) const bool kSourceMipmapped = false;

layout(set = 1, binding = 0) uniform sampler2D sourceTexture;
layout(set = 1, binding = 1) uniform sampler2D maskTexture;

layout(std430, set = 1, binding = 2) readonly buffer LayerMaskBuffer {
    vec4 transform;
    vec4 sampleRect;
    uint inverts;
    uint padding0;
    uint padding1;
    uint padding2;
} layerMask;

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

void main() {
    vec2 t = (gl_FragCoord.xy - vPixelMap.xy) * vPixelMap.zw;
    vec2 rawUV = mix(vAtlasRect.xy, vAtlasRect.zw, t);
    vec2 texSize = vec2(textureSize(sourceTexture, 0));
    vec2 uv = clampUVToSampleRect(rawUV, vSampleRect, texSize);
    vec4 color = kSourceMipmapped
        ? textureGrad(sourceTexture, uv, dFdx(rawUV), dFdy(rawUV))
        : textureLod(sourceTexture, uv, 0.0);
    vec2 maskSize = vec2(textureSize(maskTexture, 0));
    vec2 rawMaskUV = rawUV * layerMask.transform.xy + layerMask.transform.zw;
    vec2 maskUV = clampUVToSampleRect(rawMaskUV, layerMask.sampleRect, maskSize);
    float alpha = textureLod(maskTexture, maskUV, 0.0).a;
    if (layerMask.inverts != 0u) {
        alpha = 1.0 - alpha;
    }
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
    outColor = color * (compositeDrawColor(vTint, vOpacity) * coverage) * alpha;
}
