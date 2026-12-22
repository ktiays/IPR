//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450
#extension GL_GOOGLE_include_directive : require

#include "Common.glsl"
#include "RoundedClipCoverage.glsl"
#include "Sampling.glsl"
#include "CompositeCommon.glsl"
#include "AnalyticImage.glsl"
#include "ColorOperation.glsl"

layout(constant_id = 0) const bool kMipmapped = false;

struct ColorMatrixDrawParameters {
    vec4 columns[5];
    uint operation;
    uint pad0;
    uint pad1;
    uint pad2;
};

layout(set = 1, binding = 0) uniform sampler2D sourceTexture;
layout(std430, set = 1, binding = 1) readonly buffer ColorMatrixBuffer {
    ColorMatrixDrawParameters colorMatrix;
};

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
    vec2 texSize = vec2(textureSize(sourceTexture, 0));
    vec2 rawUV = mix(vAtlasRect.xy, vAtlasRect.zw, t);
    vec2 uv = clampUVToSampleRect(rawUV, vSampleRect, texSize);
    vec4 sampleVal = kMipmapped
        ? textureGrad(sourceTexture, uv, dFdx(rawUV), dFdy(rawUV))
        : textureLod(sourceTexture, uv, 0.0);
    vec4 drawCol = compositeDrawColor(vTint, vOpacity);
    vec4 result = colorOperation(sampleVal, colorMatrix.columns, colorMatrix.operation) * drawCol;
    float coverage = 1.0;
    if (vClipCount > 0u || any(greaterThanEqual(vEdgeCoverage, vec4(0.0)))) {
        coverage = evaluateCompositeCoverage(kCompositeGeneral, t, vLocalSize, vEdgeCoverage, vClipOffset, vClipCount);
    }
    outColor = result * coverage;
}
