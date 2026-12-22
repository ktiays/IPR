//
//  Created by ktiays on 2026/11/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//


struct BackdropLumaUniforms {
    originX: u32,
    originY: u32,
    boundsX: u32,
    boundsY: u32,
    iterations: u32,
    threadGroupCount: u32,
}

@group(0) @binding(0) var<storage, read> uniforms: BackdropLumaUniforms;
@group(0) @binding(1) var sourceTexture: texture_2d<f32>;
@group(0) @binding(2) var<storage, read_write> partialSums: array<vec4f>;
@group(0) @binding(3) var<storage, read> sumInputs: array<vec4f>;
@group(0) @binding(4) var<storage, read_write> destination: array<vec4f>;

var<workgroup> tgMem: array<vec4f, 256>;

@compute @workgroup_size(16, 16, 1)
fn backdropAverageLumaKernel(
    @builtin(local_invocation_index) lid: u32,
    @builtin(workgroup_id) groupId: vec3u,
    @builtin(num_workgroups) groupSize: vec3u,
    @builtin(global_invocation_id) gid: vec3u
) {
    let u = uniforms;
    var sum = vec4f(0.0);
    var pos = vec2u(gid.x * 8u + u.originX, gid.y + u.originY);
    for (var i: u32 = 0u; i < 8u; i = i + 1u) {
        if (pos.x < u.boundsX && pos.y < u.boundsY) {
            sum += textureLoad(sourceTexture, pos, 0);
            pos.x += 1u;
        }
    }
    tgMem[lid] = sum;
    workgroupBarrier();
    for (var s: u32 = 128u; s > 0u; s = s >> 1u) {
        if (lid < s) {
            tgMem[lid] += tgMem[lid + s];
        }
        workgroupBarrier();
    }
    if (lid == 0u) {
        partialSums[groupId.y * groupSize.x + groupId.x] = tgMem[0];
    }
}

@compute @workgroup_size(256, 1, 1)
fn backdropSumLumaKernel(@builtin(local_invocation_index) lid: u32) {
    let u = uniforms;
    let start = lid * u.iterations;
    let end = min(start + u.iterations, u.threadGroupCount);
    var sum = vec4f(0.0);
    for (var i: u32 = start; i < end; i = i + 1u) {
        sum += sumInputs[i];
    }
    tgMem[lid] = sum;
    workgroupBarrier();
    for (var s: u32 = 128u; s > 0u; s = s >> 1u) {
        if (lid < s) {
            tgMem[lid] += tgMem[lid + s];
        }
        workgroupBarrier();
    }
    if (lid == 0u) {
        destination[0] = tgMem[0];
    }
}
