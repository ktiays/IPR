//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// A rounded-clip container's corner mask on the packed route (CornerMask.wgsl): the save of the corner regions
// and the two-draw restore. Assembled after Common.glsl and AnalyticImage.glsl. `IPR_CORNER_SAVE`,
// `IPR_CORNER_MULTIPLY` or `IPR_CORNER_ADD` selects the program.

#ifdef IPR_CORNER_SAVE

#ifdef IPR_VERTEX
// One instanced quad per saved corner region in the atlas: its clip-space bounds in the saved atlas and its
// texel offset from the destination (WGSL's `SavedRegion`, read as instance attributes).
layout(location = 0) in vec4 inClipRect;
layout(location = 1) in ivec2 inOffset;

flat out ivec2 vOffset;

void main() {
    vec2 corner = stripCorner(gl_VertexID);
    gl_Position = iprPosition(vec4(mix(inClipRect.xy, inClipRect.zw, corner), 0.0, 1.0));
    vOffset = inOffset;
}
#endif

#ifdef IPR_FRAGMENT
uniform sampler2D destination;
flat in ivec2 vOffset;
layout(location = 0) out vec4 fragColor;

// `cornerMaskSaveFragment`: each texel of the region's part of the saved copy takes the destination texel it
// covers.
void main() {
    fragColor = texelFetch(destination, ivec2(gl_FragCoord.xy) - vOffset, 0);
}
#endif

#else

layout(std140) uniform CornerMaskParameters {
    // Destination pixels to clip space.
    vec4 projection;
    vec2 blend;
    // 0: circular, nonzero: continuous.
    uint continuous;
    // When nonzero, clamps corner coordinates to [-1, 0] before evaluating coverage.
    uint clampsCoordinates;
} parameters;

#ifdef IPR_VERTEX
// `rendering::CornerMaskVertex`.
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inCoordinate;
layout(location = 2) in vec2 inSavedCoordinate;

out vec2 vCoordinate;
out vec2 vSavedCoordinate;

// Transforms destination pixel coordinates to clip space.
void main() {
    gl_Position = iprPosition(vec4(inPosition * parameters.projection.xy + parameters.projection.zw, 0.0, 1.0));
    vCoordinate = inCoordinate;
    vSavedCoordinate = inSavedCoordinate;
}
#endif

#ifdef IPR_FRAGMENT
uniform sampler2D saved;
in vec2 vCoordinate;
in vec2 vSavedCoordinate;
layout(location = 0) out vec4 fragColor;

float cornerImageCoverage(vec2 coordinate) {
    vec2 uv = (parameters.clampsCoordinates != 0u) ? clamp(coordinate, vec2(-1.0), vec2(0.0)) : coordinate;
    float circle = circleImageCoverage(uv);
    float continuous = supercircleImageCoverage(uv, parameters.blend);
    return (parameters.continuous != 0u) ? continuous : circle;
}

// The saved copy at a pixel coordinate: nearest, clamped to its edge.
vec4 savedTexel(vec2 coordinate) {
    ivec2 size = textureSize(saved, 0);
    return texelFetch(saved, clamp(ivec2(floor(coordinate)), ivec2(0), size - 1), 0);
}

void main() {
    #ifdef IPR_CORNER_MULTIPLY
        // First draw: the destination times the corner image's coverage, which the blend takes as the source
        // alpha.
        fragColor = vec4(cornerImageCoverage(vCoordinate));
    #else
        // Second draw: the saved copy times the corner image's inverse, added to the destination.
        float coverage = cornerImageCoverage(vCoordinate);
        fragColor = savedTexel(vSavedCoordinate) * (1.0 - coverage);
    #endif
}
#endif

#endif
