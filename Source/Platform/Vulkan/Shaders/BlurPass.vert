//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

struct BlurVertex {
    vec2 position;
    vec2 texcoord;
    vec2 sourceTexcoord;
};

layout(std430, set = 0, binding = 2) readonly buffer VertexBuffer {
    BlurVertex vertices[];
};

layout(std430, set = 0, binding = 3) readonly buffer VertexUniformBuffer {
    vec4 projection;
    vec2 textureScale;
    vec2 sourceTextureScale;
} vertexUniforms;

layout(location = 0) out vec2 outTexcoord0;
layout(location = 1) out vec2 outTexcoord1;

void main() {
    BlurVertex v = vertices[gl_VertexIndex];
    vec4 p = vertexUniforms.projection;
    vec2 clip = vec2(p.x * v.position.x + p.z, p.y * v.position.y + p.w);
    gl_Position = vec4(clip.x, -clip.y, 0.0, 1.0);
    outTexcoord0 = vertexUniforms.textureScale * v.texcoord;
    outTexcoord1 = vertexUniforms.sourceTextureScale * v.sourceTexcoord;
}
