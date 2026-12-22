//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Layer shadows drawn in their destination's composite pass.
// Assembled after Common.glsl, RoundedClipCoverage.glsl, Sampling.glsl, Composite.glsl, and AnalyticImage.glsl.

const uint kShadowSolid = 0u;
const uint kShadowPath = 1u;
const uint kShadowRectangle = 2u;
const uint kShadowRounded = 3u;

const uint kShadowSourceNone = 0u;
const uint kShadowSourceRectangle = 1u;
const uint kShadowSourceCircular = 2u;

layout(std140) uniform ShadowParameters {
    vec4 color;
    vec4 coefficients[2];
    vec4 sourceRect;
    uint kind;
    uint inverted;
    uint punchout;
    uint sourceKind;
    vec4 sourceParameters;
    vec4 meshTransform;
} shadow;

#ifdef IPR_VERTEX
#ifdef IPR_SHADOW_MESH

layout(location = 11) in vec2 inMeshPosition;
layout(location = 12) in vec2 inMeshPrimary;
layout(location = 13) in vec2 inMeshSource;

out vec2 vPrimary;
out vec2 vSource;

void main() {
    gl_Position = iprPosition(vec4(inMeshPosition * shadow.meshTransform.xy + shadow.meshTransform.zw, 0.0, 1.0));
    vPrimary = inMeshPrimary;
    vSource = inMeshSource;
    passInstance();
}

#endif
#endif

#ifdef IPR_FRAGMENT

uniform sampler2D shadowSource;
uniform sampler2D gaussianTexture;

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

#ifndef IPR_SHADOW_MESH

void main() {
    vec2 t = compositePosition();
    vec2 uv = mix(vAtlasRect.xy, vAtlasRect.zw, t);
    float coverage = compositeCoverage(t);
    float rectangle = gaussianLookup(uv);
    float path = texture(sourceTexture, uv).r;
    vec2 sourceUV = mix(shadow.sourceRect.xy, shadow.sourceRect.zw, t);
    float sourceMask = texture(shadowSource, sourceUV).r;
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
    fragColor = color * coverage;
}

#else

in vec2 vPrimary;
in vec2 vSource;

void main() {
    vec2 t = compositePosition();
    float coverage = compositeCoverageOf(t, vLocalSize, vEdgeCoverage, vClipOffset, vClipCount);
    float primary = (shadow.kind == kShadowRectangle)
        ? gaussianLookup(vPrimary)
        : roundedShadowCoverage(vPrimary);
    float source = shadowSourceCoverage(vSource);
    vec4 color = shadow.color * vOpacity * primary * (1.0 - source);
    fragColor = color * coverage;
}

#endif

#endif
