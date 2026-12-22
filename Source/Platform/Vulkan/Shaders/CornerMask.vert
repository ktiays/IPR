//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

layout(std430, set = 0, binding = 1) readonly buffer CornerMaskParametersBuffer {
    vec4 projection;
    vec2 blend;
    uint continuous;
    uint clampsCoordinates;
} parameters;

layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inCoordinate;
layout(location = 2) in vec2 inSavedCoordinate;

layout(location = 0) out vec2 outCoordinate;
layout(location = 1) out vec2 outSavedCoordinate;

void main() {
    vec2 clip = inPosition * parameters.projection.xy + parameters.projection.zw;
    gl_Position = vec4(clip.x, -clip.y, 0.0, 1.0);
    outCoordinate = inCoordinate;
    outSavedCoordinate = inSavedCoordinate;
}
