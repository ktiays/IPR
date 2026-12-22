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

layout(std430, set = 0, binding = 0) readonly buffer MeshParameterBuffer {
    MeshParameters u;
};

layout(set = 0, binding = 2) uniform sampler2D sourceTexture;

layout(location = 0) in vec2 vTexcoord;

layout(location = 0) out vec4 outColor;

void main() {
    vec2 texcoord = clamp(vTexcoord, u.textureClamp.xy, u.textureClamp.zw);
    vec4 value = texture(sourceTexture, texcoord);
    bool inside = true;
    for (uint index = 0u; index < u.clipPlaneCount; ++index) {
        vec4 plane = u.clipPlanes[index];
        inside = inside && (plane.x * gl_FragCoord.x + plane.y * gl_FragCoord.y + plane.z >= 0.0);
    }
    outColor = inside ? value : vec4(0.0);
}
