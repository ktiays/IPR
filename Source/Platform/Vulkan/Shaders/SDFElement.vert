//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

struct SDFElementVertex {
    vec2 position;
    vec2 coordinate;
};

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

layout(std430, set = 0, binding = 0) readonly buffer VertexBuffer {
    SDFElementVertex elementVertices[];
};

layout(std430, set = 0, binding = 1) readonly buffer UniformBuffer {
    SDFElementUniforms element;
};

layout(location = 0) out vec2 vCoordinate;

void main() {
    SDFElementVertex v = elementVertices[gl_VertexIndex];
    gl_Position = vec4(
        v.position.x / element.targetSize.x * 2.0 - 1.0,
        v.position.y / element.targetSize.y * 2.0 - 1.0,
        0.0,
        1.0
    );
    vCoordinate = v.coordinate;
}
