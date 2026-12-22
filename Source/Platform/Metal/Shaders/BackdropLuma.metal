//
//  Created by ktiays on 2026/11/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;

kernel void backdropAverageLumaKernel(
    texture2d<float, access::read> source [[texture(0)]],
    constant BackdropLumaUniforms &u [[buffer(0)]],
    device float4 *partialSums [[buffer(1)]],
    ushort lid [[thread_index_in_threadgroup]],
    ushort2 groupId [[threadgroup_position_in_grid]],
    ushort2 groupSize [[threadgroups_per_grid]],
    uint2 gid [[thread_position_in_grid]]
) {
    threadgroup float4 tgMem[256];
    float4 sum = 0.0f;
    uint2 pos = uint2(gid.x * 8u + u.originX, gid.y + u.originY);
    for (int i = 0; i < 8; ++i) {
        if (pos.x < u.boundsX && pos.y < u.boundsY) {
            sum += source.read(pos);
            pos.x += 1u;
        }
    }
    tgMem[lid] = sum;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for (ushort s = 128; s > 0; s >>= 1) {
        if (lid < s) {
            tgMem[lid] += tgMem[lid + s];
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    if (lid == 0) {
        partialSums[uint(groupId.y) * uint(groupSize.x) + uint(groupId.x)] = tgMem[0];
    }
}

kernel void backdropSumLumaKernel(
    constant BackdropLumaUniforms &u [[buffer(0)]],
    device const float4 *partialSums [[buffer(1)]],
    device float4 *destination [[buffer(2)]],
    ushort lid [[thread_index_in_threadgroup]]
) {
    threadgroup float4 tgMem[256];
    uint start = uint(lid) * u.iterations;
    uint end = min(start + u.iterations, u.threadGroupCount);
    float4 sum = 0.0f;
    for (uint i = start; i < end; ++i) {
        sum += partialSums[i];
    }
    tgMem[lid] = sum;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for (ushort s = 128; s > 0; s >>= 1) {
        if (lid < s) {
            tgMem[lid] += tgMem[lid + s];
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    if (lid == 0) {
        destination[0] = tgMem[0];
    }
}
