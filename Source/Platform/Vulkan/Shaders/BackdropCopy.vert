//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

struct BackdropCopyVertex {
    vec2 position;
    vec2 texcoord;
};

layout(std430, set = 0, binding = 1) readonly buffer VertexBuffer {
    BackdropCopyVertex vertices[];
};

layout(std430, set = 0, binding = 2) readonly buffer UniformBuffer {
    vec2 targetSize;
    vec2 sourceSize;
    vec4 offsets[4];
    vec4 weights;
} u;

layout(location = 0) out vec2 outTexcoord;

void main() {
    BackdropCopyVertex v = vertices[gl_VertexIndex];
    vec2 clip = v.position / u.targetSize * 2.0 - 1.0;
    gl_Position = vec4(clip, 0.0, 1.0);
    outTexcoord = v.texcoord / u.sourceSize;
}
