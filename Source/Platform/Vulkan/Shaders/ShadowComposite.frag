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

const uint kShadowSolid = 0u;
const uint kShadowPath = 1u;
const uint kShadowRectangle = 2u;
const uint kShadowRounded = 3u;

const uint kShadowSourceNone = 0u;
const uint kShadowSourceRectangle = 1u;
const uint kShadowSourceCircular = 2u;

struct ShadowParameters {
    vec4 color;
    vec4 coefficients[2];
    vec4 sourceRect;
    uint kind;
    uint inverted;
    uint punchout;
    uint sourceKind;
    vec4 sourceParameters;
    vec4 meshTransform;
};

layout(set = 1, binding = 0) uniform sampler2D primaryTexture;
layout(set = 1, binding = 1) uniform sampler2D gaussianTexture;
layout(set = 1, binding = 2) uniform sampler2D shadowSourceTexture;
layout(std430, set = 1, binding = 3) readonly buffer ShadowBuffer {
    ShadowParameters shadow;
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

float roundedShadowCoverage(vec2 coordinate) {
    float radius = length(coordinate);
    float t = saturate(min(coordinate.x, coordinate.y) / max(coordinate.x, coordinate.y));
    vec4 a = shadow.coefficients[0];
    vec4 b = shadow.coefficients[1];
    float polynomial = (((a.x * t + a.y) * t + a.z) * t + a.w) * t + b.x;
    float smoothStepWeight = t * t * (3.0 - 2.0 * t);
    float signedOffset = (radius - 1.0 - radius * (t * t) * polynomial) * (b.y + smoothStepWeight * b.z);
    return gaussianShadowFalloff(signedOffset);
}

float shadowSourceCoverage(vec2 uv) {
    if (shadow.sourceKind == kShadowSourceRectangle) {
        vec2 coverage = saturate((1.0 - abs(uv)) / max(fwidth(uv), vec2(1e-4)) + 0.5);
        return coverage.x * coverage.y;
    }
    if (shadow.sourceKind == kShadowSourceCircular) {
        return circleImageCoverage(uv);
    }
    return supercircleImageCoverage(uv, shadow.sourceParameters.xy);
}

float gaussianLookup(vec2 uv) {
    return textureLod(gaussianTexture, uv, 0.0).r;
}

void main() {
    vec2 t = (gl_FragCoord.xy - vPixelMap.xy) * vPixelMap.zw;
    vec2 uv = mix(vAtlasRect.xy, vAtlasRect.zw, t);
    float coverage = evaluateCompositeCoverage(kCompositeGeneral, t, vLocalSize, vEdgeCoverage, vClipOffset, vClipCount);
    float rectangle = gaussianLookup(uv);
    float path = texture(primaryTexture, uv).r;
    vec2 sourceUV = mix(shadow.sourceRect.xy, shadow.sourceRect.zw, t);
    float sourceMask = texture(shadowSourceTexture, sourceUV).r;
    float mask = 1.0;
    if (shadow.kind == kShadowRectangle) {
        mask = rectangle;
    } else if (shadow.kind == kShadowRounded) {
        mask = roundedShadowCoverage(uv);
    } else if (shadow.kind == kShadowPath) {
        mask = path;
    }
    if (shadow.inverted != 0u) {
        mask = 1.0 - mask;
    }
    vec4 color = shadow.color * vOpacity * mask;
    if (shadow.punchout != 0u) {
        float original = (shadow.sourceKind == kShadowSourceNone) ? sourceMask : shadowSourceCoverage(sourceUV);
        color *= 1.0 - original;
    }
    outColor = color * coverage;
}
