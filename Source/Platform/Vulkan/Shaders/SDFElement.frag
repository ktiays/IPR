//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450
#extension GL_GOOGLE_include_directive : require

#include "Common.glsl"
#include "SDFElement.glsl"

#ifndef IPR_SDF_READS_DESTINATION
#define IPR_SDF_READS_DESTINATION 0
#endif

struct SDFElementUniforms {
    vec4 radii;
    vec4 gradientMatrix;
    vec2 halfSize;
    vec2 blend;
    vec2 targetSize;
    float ovalization;
    float smoothness;
    int perCorner;
    int box;
    int pad0;
    int pad1;
};

layout(std430, set = 0, binding = 1) readonly buffer UniformBuffer {
    SDFElementUniforms element;
};

#if IPR_SDF_READS_DESTINATION == 1
layout(constant_id = 0) const uint kBlendKind = 0u;
layout(set = 0, binding = 2) uniform sampler2D destination;
#elif IPR_SDF_READS_DESTINATION == 2
layout(constant_id = 0) const uint kBlendKind = 0u;
layout(input_attachment_index = 0, set = 0, binding = 2) uniform subpassInput destinationInput;
#endif

layout(location = 0) in vec2 vCoordinate;
layout(location = 0) out vec4 outColor;

void main() {
    vec4 texel = sdfElementTexel(
        vCoordinate,
        element.halfSize,
        element.radii,
        element.blend,
        element.perCorner != 0,
        element.ovalization,
        element.gradientMatrix,
        element.box != 0
    );
    #if IPR_SDF_READS_DESTINATION == 1
    vec4 prior = texelFetch(destination, ivec2(gl_FragCoord.xy), 0);
    if (kBlendKind == 0u) {
        outColor = sdfUnion(texel, prior, element.smoothness);
    } else {
        outColor = sdfSubtraction(texel, prior, element.smoothness);
    }
    #elif IPR_SDF_READS_DESTINATION == 2
    vec4 prior = subpassLoad(destinationInput);
    if (kBlendKind == 0u) {
        outColor = sdfUnion(texel, prior, element.smoothness);
    } else {
        outColor = sdfSubtraction(texel, prior, element.smoothness);
    }
    #else
    outColor = texel;
    #endif
}
