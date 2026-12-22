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
#include "SDFElement.glsl"
#include "SDFEffect.glsl"

#ifndef IPR_SDF_EFFECT_KIND
#define IPR_SDF_EFFECT_KIND 0
#endif

layout(set = 1, binding = 0) uniform sampler2D sourceTexture;

#if IPR_SDF_EFFECT_KIND == 0
layout(std430, set = 1, binding = 1) readonly buffer EffectUniformBuffer {
    SDFGlassDisplacementUniforms u;
};
#elif IPR_SDF_EFFECT_KIND == 1
layout(std430, set = 1, binding = 1) readonly buffer EffectUniformBuffer {
    SDFKeyFillHighlightUniforms u;
};
#elif IPR_SDF_EFFECT_KIND == 2
layout(std430, set = 1, binding = 1) readonly buffer EffectUniformBuffer {
    SDFDiffuseKeyFillHighlightUniforms u;
};
#else
layout(std430, set = 1, binding = 1) readonly buffer EffectUniformBuffer {
    SDFVisualizationUniforms u;
};
#endif

layout(std430, set = 1, binding = 2) readonly buffer InputSizeBuffer {
    vec2 sdfInputSize;
    vec2 sdfInputPad;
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
    vec2 pixel = mix(vAtlasRect.xy, vAtlasRect.zw, t) * sdfInputSize;
    float coverage = vOpacity * evaluateCompositeCoverage(
        kCompositeGeneral,
        t,
        vLocalSize,
        vEdgeCoverage,
        vClipOffset,
        vClipCount
    );
    vec4 texel = effectTexel(u.field, sourceTexture, pixel);
    #if IPR_SDF_EFFECT_KIND == 0
    vec4 color = sdfGlassDisplacementColor(texel, u);
    #elif IPR_SDF_EFFECT_KIND == 1
    vec4 color = sdfKeyFillHighlightColor(texel, u);
    #elif IPR_SDF_EFFECT_KIND == 2
    vec4 color = sdfDiffuseKeyFillHighlightColor(texel, u);
    #else
    vec4 color = sdfVisualizationColor(texel, u);
    #endif
    outColor = color * (vec4(vTint.rgb, 1.0) * coverage);
}
