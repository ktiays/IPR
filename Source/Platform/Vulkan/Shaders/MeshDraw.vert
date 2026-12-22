//
//  Created by ktiays on 2026/11/17.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

struct MeshParameters {
    vec4 matrix[4];
    vec4 textureClamp;
    vec4 clipPlanes[4];
    uint clipPlaneCount;
    uint padding0;
    uint padding1;
    uint padding2;
};

struct MeshVertex {
    vec4 position;
    vec2 texcoord;
    vec2 padding;
};

layout(std430, set = 0, binding = 0) readonly buffer MeshParameterBuffer {
    MeshParameters u;
};

layout(std430, set = 0, binding = 1) readonly buffer MeshVertexBuffer {
    MeshVertex vertices[];
};

layout(location = 0) out vec2 vTexcoord;

void main() {
    MeshVertex v = vertices[gl_VertexIndex];
    mat4 matrix = mat4(u.matrix[0], u.matrix[1], u.matrix[2], u.matrix[3]);
    vec4 clip = matrix * v.position;
    gl_Position = vec4(clip.x, -clip.y, clip.z, clip.w);
    vTexcoord = v.texcoord;
}
