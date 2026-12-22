//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// The mesh draw (`rendering::MeshDraw`), ported from the Metal backend's `meshDrawVertex` and
// `meshDrawFragment` (Metal/Shaders/MeshDraw.metal): each homogeneous position is mapped by the draw's
// matrix, the texture coordinate interpolates perspective-correctly over the face's projective weights, is
// clamped to the draw's texels and samples the group with the layer's filters. Pixels outside the layer's
// bounds clip planes write nothing (transparent, which the source-over blend leaves unchanged): the sample
// stays in uniform control flow.

// Metal's `shader::MeshUniforms`.
struct MeshParameters {
    matrix: array<vec4f, 4>,
    textureClamp: vec4f,
    clipPlanes: array<vec4f, 4>,
    clipPlaneCount: u32,
}

// Metal's `shader::MeshVertex`.
struct MeshVertex {
    position: vec4f,
    texcoord: vec2f,
}

@group(0) @binding(0) var<storage, read> u: MeshParameters;
@group(0) @binding(1) var<storage, read> vertices: array<MeshVertex>;
@group(0) @binding(2) var sourceTexture: texture_2d<f32>;
@group(0) @binding(3) var sourceSampler: sampler;

struct MeshDrawOut {
    @builtin(position) position: vec4f,
    @location(0) texcoord: vec2f,
}

@vertex
fn meshDrawVertex(@builtin(vertex_index) index: u32) -> MeshDrawOut {
    let input = vertices[index];
    let matrix = mat4x4f(u.matrix[0], u.matrix[1], u.matrix[2], u.matrix[3]);
    var out: MeshDrawOut;
    out.position = matrix * input.position;
    out.texcoord = input.texcoord;
    return out;
}

@fragment
fn meshDrawFragment(in: MeshDrawOut) -> @location(0) vec4f {
    let texcoord = clamp(in.texcoord, u.textureClamp.xy, u.textureClamp.zw);
    let value = textureSample(sourceTexture, sourceSampler, texcoord);
    var inside = true;
    for (var index = 0u; index < u.clipPlaneCount; index++) {
        let plane = u.clipPlanes[index];
        inside = inside && plane.x * in.position.x + plane.y * in.position.y + plane.z >= 0.0;
    }
    return select(vec4f(0.0), value, inside);
}
