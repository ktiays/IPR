//
//  Created by ktiays on 2026/12/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450
#extension GL_GOOGLE_include_directive : require

#include "Common.glsl"
#include "AnalyticImage.glsl"

layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput destination;

layout(std430, set = 0, binding = 1) readonly buffer CornerMaskParametersBuffer {
    vec4 projection;
    vec2 blend;
    uint continuous;
    uint clampsCoordinates;
} parameters;

layout(input_attachment_index = 1, set = 0, binding = 2) uniform subpassInput saved;

layout(location = 0) in vec2 inCoordinate;
layout(location = 1) in vec2 inSavedCoordinate;

layout(location = 0) out vec4 outColor;

float cornerImageCoverage(vec2 coordinate) {
    vec2 uv = (parameters.clampsCoordinates != 0u) ? clamp(coordinate, vec2(-1.0), vec2(0.0)) : coordinate;
    float circle = circleImageCoverage(uv);
    float continuous = supercircleImageCoverage(uv, parameters.blend);
    return (parameters.continuous != 0u) ? continuous : circle;
}

void main() {
    float coverage = cornerImageCoverage(inCoordinate);
    outColor = mix(subpassLoad(saved), subpassLoad(destination), coverage);
}
