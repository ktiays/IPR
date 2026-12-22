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

layout(constant_id = 0) const uint kVariant = 4u;
layout(constant_id = 1) const bool kSolid = false;
layout(constant_id = 2) const bool kMipmapped = false;

layout(set = 1, binding = 0) uniform sampler2D sourceTexture;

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
    vec4 color;
    if (kSolid) {
        color = vAtlasRect;
    } else {
        vec2 texSize = vec2(textureSize(sourceTexture, 0));
        vec2 rawUV = mix(vAtlasRect.xy, vAtlasRect.zw, t);
        vec2 uv = clampUVToSampleRect(rawUV, vSampleRect, texSize);
        if (kMipmapped) {
            vec2 dx = dFdx(rawUV);
            vec2 dy = dFdy(rawUV);
            color = textureGrad(sourceTexture, uv, dx, dy);
        } else {
            color = textureLod(sourceTexture, uv, 0.0);
        }
    }
    vec4 drawCol = compositeDrawColor(vTint, vOpacity);
    if (kVariant == kCompositePlain) {
        outColor = color * drawCol;
        return;
    }
    float coverage = evaluateCompositeCoverage(kVariant, t, vLocalSize, vEdgeCoverage, vClipOffset, vClipCount);
    outColor = color * (drawCol * coverage);
}
