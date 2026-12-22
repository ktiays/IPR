//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;


struct MeshDrawOut {
    float4 position [[position]];
    float2 texcoord;
};

vertex MeshDrawOut meshDrawVertex(
    uint vertexId [[vertex_id]],
    const device MeshVertex *vertices [[buffer(0)]],
    constant MeshUniforms &uniforms [[buffer(1)]]
) {
    const MeshVertex input = vertices[vertexId];
    const float4x4 matrix(uniforms.matrix[0], uniforms.matrix[1], uniforms.matrix[2], uniforms.matrix[3]);
    MeshDrawOut out;
    out.position = matrix * input.position;
    out.texcoord = input.texcoord;
    return out;
}

fragment float4 meshDrawFragment(
    MeshDrawOut in [[stage_in]],
    constant MeshUniforms &uniforms [[buffer(0)]],
    texture2d<float> source [[texture(0)]],
    sampler textureSampler [[sampler(0)]]
) {
    for (uint index = 0; index < uniforms.clipPlaneCount; ++index) {
        const float4 plane = uniforms.clipPlanes[index];
        if (plane.x * in.position.x + plane.y * in.position.y + plane.z < 0) {
            discard_fragment();
        }
    }
    const float2 texcoord = clamp(in.texcoord, uniforms.textureClamp.xy, uniforms.textureClamp.zw);
    return source.sample(textureSampler, texcoord);
}
