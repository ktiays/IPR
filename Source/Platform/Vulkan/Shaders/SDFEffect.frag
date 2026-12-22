//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450
#extension GL_GOOGLE_include_directive : require

#include "Common.glsl"
#include "SDFElement.glsl"
#include "SDFEffect.glsl"

#ifndef IPR_SDF_EFFECT_KIND
#define IPR_SDF_EFFECT_KIND 0
#endif

layout(set = 0, binding = 0) uniform sampler2D fieldSurface;

#if IPR_SDF_EFFECT_KIND == 0
layout(std430, set = 0, binding = 1) readonly buffer EffectUniformBuffer {
    SDFGlassDisplacementUniforms u;
};
#elif IPR_SDF_EFFECT_KIND == 1
layout(std430, set = 0, binding = 1) readonly buffer EffectUniformBuffer {
    SDFKeyFillHighlightUniforms u;
};
#elif IPR_SDF_EFFECT_KIND == 2
layout(std430, set = 0, binding = 1) readonly buffer EffectUniformBuffer {
    SDFDiffuseKeyFillHighlightUniforms u;
};
#else
layout(std430, set = 0, binding = 1) readonly buffer EffectUniformBuffer {
    SDFVisualizationUniforms u;
};
#endif

layout(location = 0) out vec4 outColor;

void main() {
    vec4 texel = effectTexel(u.field, fieldSurface, gl_FragCoord.xy);
    #if IPR_SDF_EFFECT_KIND == 0
    outColor = sdfGlassDisplacementColor(texel, u);
    #elif IPR_SDF_EFFECT_KIND == 1
    outColor = sdfKeyFillHighlightColor(texel, u);
    #elif IPR_SDF_EFFECT_KIND == 2
    outColor = sdfDiffuseKeyFillHighlightColor(texel, u);
    #else
    outColor = sdfVisualizationColor(texel, u);
    #endif
}
