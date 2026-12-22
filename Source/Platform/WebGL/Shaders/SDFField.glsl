//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Distance field element draws and full-screen SDF effects assembled after SDFElement.glsl and
// SDFEffect.glsl. `IPR_SDF_ELEMENT` selects an element program (`IPR_SDF_ELEMENT_UNION` or
// `IPR_SDF_ELEMENT_SUBTRACTION` combine with the accumulated field); otherwise `IPR_SDF_EFFECT_KIND`
// selects the effect pass.

#ifdef IPR_SDF_ELEMENT

layout(std140) uniform SDFElementUniforms {
    vec4 radii;
    vec4 gradientMatrix;
    vec2 halfSize;
    vec2 blend;
    vec2 targetSize;
    float ovalization;
    float smoothness;
    int perCorner;
    int box;
} element;

#ifdef IPR_VERTEX

layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inCoordinate;

out vec2 vCoordinate;

void main() {
    gl_Position = iprPosition(vec4(
        inPosition.x / element.targetSize.x * 2.0 - 1.0,
        1.0 - inPosition.y / element.targetSize.y * 2.0,
        0.0,
        1.0
    ));
    vCoordinate = inCoordinate;
}

#endif

#ifdef IPR_FRAGMENT

in vec2 vCoordinate;
uniform sampler2D destination;
layout(location = 0) out vec4 fragColor;

vec4 elementTexel() {
    return sdfElementTexel(
        vCoordinate,
        element.halfSize,
        element.radii,
        element.blend,
        element.perCorner != 0,
        element.ovalization,
        element.gradientMatrix,
        element.box != 0
    );
}

void main() {
    #if defined(IPR_SDF_ELEMENT_UNION)
        fragColor = sdfUnion(elementTexel(), texelFetch(destination, ivec2(gl_FragCoord.xy), 0), element.smoothness);
    #elif defined(IPR_SDF_ELEMENT_SUBTRACTION)
        fragColor = sdfSubtraction(elementTexel(), texelFetch(destination, ivec2(gl_FragCoord.xy), 0), element.smoothness);
    #else
        fragColor = elementTexel();
    #endif
}

#endif

#else

#ifdef IPR_VERTEX
void main() {
    gl_Position = iprPosition(vec4(stripCorner(gl_VertexID) * 2.0 - 1.0, 0.0, 1.0));
}
#endif

#ifdef IPR_FRAGMENT
uniform sampler2D surface;
layout(location = 0) out vec4 fragColor;

void main() {
    fragColor = IPR_SDF_EFFECT_COLOR(effectTexel(effect.field, surface, gl_FragCoord.xy));
}
#endif

#endif
