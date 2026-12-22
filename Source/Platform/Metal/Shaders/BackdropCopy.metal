//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;


struct BackdropCopyOut {
    float4 position [[position]];
    float2 texcoord;
};

vertex BackdropCopyOut backdropCopyVertex(
    uint vertexID [[vertex_id]],
    const device BackdropCopyVertex *vertices [[buffer(0)]],
    constant BackdropCopyUniforms &u [[buffer(1)]]
) {
    const BackdropCopyVertex v = vertices[vertexID];
    BackdropCopyOut out;
    const float2 clip = v.position / u.targetSize * 2.0 - 1.0;
    out.position = float4(clip.x, -clip.y, 0.0, 1.0);
    out.texcoord = v.texcoord / u.sourceSize;
    return out;
}

fragment float4 backdropCopyFragment(
    BackdropCopyOut in [[stage_in]], texture2d<float> source [[texture(0)]], sampler textureSampler [[sampler(0)]]
) {
    return source.sample(textureSampler, in.texcoord);
}

fragment half4 backdropCopyHalfFragment(
    BackdropCopyOut in [[stage_in]], texture2d<half> source [[texture(0)]], sampler textureSampler [[sampler(0)]]
) {
    return source.sample(textureSampler, in.texcoord);
}

fragment float4 backdropDownsample4Fragment(
    BackdropCopyOut in [[stage_in]],
    texture2d<float> source [[texture(0)]],
    sampler textureSampler [[sampler(0)]],
    constant BackdropCopyUniforms &u [[buffer(0)]]
) {
    const float2 texel = 1.0 / u.sourceSize;
    float4 sum = float4(0.0);
    for (int index = 0; index < 4; ++index) {
        sum = fma(source.sample(textureSampler, in.texcoord + u.offsets[index].xy * texel), u.weights[index], sum);
    }
    return sum;
}

fragment half4 backdropDownsample4HalfFragment(
    BackdropCopyOut in [[stage_in]],
    texture2d<half> source [[texture(0)]],
    sampler textureSampler [[sampler(0)]],
    constant BackdropCopyUniforms &u [[buffer(0)]]
) {
    const float2 texel = 1.0 / u.sourceSize;
    half4 sum = half4(0.0h);
    for (int index = 0; index < 4; ++index) {
        sum = fma(source.sample(textureSampler, in.texcoord + u.offsets[index].xy * texel), half(u.weights[index]), sum);
    }
    return sum;
}

// Sixteen-tap downsample: the four offsets, then each with y negated, then with x negated, then
// with both.
fragment float4 backdropDownsample8Fragment(
    BackdropCopyOut in [[stage_in]],
    texture2d<float> source [[texture(0)]],
    sampler textureSampler [[sampler(0)]],
    constant BackdropCopyUniforms &u [[buffer(0)]]
) {
    const float2 texel = 1.0 / u.sourceSize;
    const float2 signs[4] = {float2(1.0, 1.0), float2(1.0, -1.0), float2(-1.0, 1.0), float2(-1.0, -1.0)};
    float4 sum = float4(0.0);
    for (int sign = 0; sign < 4; ++sign) {
        for (int index = 0; index < 4; ++index) {
            const float2 offset = u.offsets[index].xy * signs[sign];
            sum = fma(source.sample(textureSampler, in.texcoord + offset * texel), 1.0 / 16.0, sum);
        }
    }
    return sum;
}

fragment half4 backdropDownsample8HalfFragment(
    BackdropCopyOut in [[stage_in]],
    texture2d<half> source [[texture(0)]],
    sampler textureSampler [[sampler(0)]],
    constant BackdropCopyUniforms &u [[buffer(0)]]
) {
    const float2 texel = 1.0 / u.sourceSize;
    const float2 signs[4] = {float2(1.0, 1.0), float2(1.0, -1.0), float2(-1.0, 1.0), float2(-1.0, -1.0)};
    half4 sum = half4(0.0h);
    for (int sign = 0; sign < 4; ++sign) {
        for (int index = 0; index < 4; ++index) {
            const float2 offset = u.offsets[index].xy * signs[sign];
            sum = fma(source.sample(textureSampler, in.texcoord + offset * texel), 0.0625h, sum);
        }
    }
    return sum;
}

// Compute backdrop capture copy. Each 32 × 32 threadgroup populates a tile in an imageblock and
// writes it out to the destination texture. Each texel samples from the first record whose region
// contains it: either a single clamped sample at `src + delta · p` through the bound sampler, or,
// when downsampling, four or sixteen bilinear taps around that position in pixel coordinates with
// edge clamping. Texels outside all records are cleared to zero when `header.clears` is set and
// retain their existing destination value otherwise.

constant bool backdropSingleQuad [[function_constant(0)]];
constant bool backdropDownsample [[function_constant(1)]];

struct BackdropTile {
    float4 color;
};

struct BackdropTileHalf {
    half4 color;
};

template <typename T>
vec<T, 4> backdropComputeSample(
    constant BackdropQuadParams &quad,
    float2 position,
    texture2d<T> source,
    sampler bound,
    constant BackdropDownsampleParams &taps
) {
    const float2 p = quad.src + quad.delta * position;
    if (backdropDownsample) {
        constexpr sampler pixels(filter::linear, coord::pixel, address::clamp_to_edge);
        vec<T, 4> sum = vec<T, 4>(0);
        if (taps.mode == 1) {
            for (int index = 0; index < 4; ++index) {
                sum = fma(source.sample(pixels, taps.offsets[index] + p), T(taps.weights[index]), sum);
            }
        } else {
            // The four offsets, then each with y negated, then with x negated, then with both, each
            // weighted one sixteenth.
            const float2 signs[4] = {float2(1.0, 1.0), float2(1.0, -1.0), float2(-1.0, 1.0), float2(-1.0, -1.0)};
            for (int sign = 0; sign < 4; ++sign) {
                for (int index = 0; index < 4; ++index) {
                    sum = fma(source.sample(pixels, taps.offsets[index] * signs[sign] + p), T(1.0 / 16.0), sum);
                }
            }
        }
        return sum;
    }
    const float2 clamped = clamp(p, quad.clamp.xy, quad.clamp.zw);
    return source.sample(bound, clamped / float2(source.get_width(), source.get_height()));
}

template <typename T>
vec<T, 4> backdropComputeColor(
    ushort2 position,
    texture2d<T> source,
    texture2d<T, access::read_write> destination,
    sampler bound,
    constant BackdropComputeHeader &header,
    constant BackdropQuadParams *quads,
    constant BackdropDownsampleParams &taps
) {
    if (position.x >= destination.get_width() || position.y >= destination.get_height()) {
        return vec<T, 4>(0);
    }
    const uint count = backdropSingleQuad ? 1 : header.quadCount;
    for (uint index = 0; index < count; ++index) {
        constant BackdropQuadParams &quad = quads[index];
        const bool inRegion = quad.region[0] <= position.x && quad.region[2] > position.x && quad.region[1] <= position.y &&
                              quad.region[3] > position.y;
        if (inRegion) {
            return backdropComputeSample(quad, float2(position), source, bound, taps);
        }
    }
    return header.clears != 0 ? vec<T, 4>(0) : destination.read(position);
}

kernel void backdropCaptureComputeTileKernel(
    imageblock<BackdropTile, imageblock_layout_explicit> tile,
    ushort2 local [[thread_position_in_threadgroup]],
    ushort2 group [[threadgroup_position_in_grid]],
    texture2d<float> source [[texture(0)]],
    texture2d<float, access::read_write> destination [[texture(1)]],
    sampler bound [[sampler(0)]],
    constant BackdropComputeHeader &header [[buffer(0)]],
    constant BackdropQuadParams *quads [[buffer(1)]],
    constant BackdropDownsampleParams &taps [[buffer(2)]]
) {
    const ushort2 origin = ushort2(header.originX, header.originY) + group * 32;
    threadgroup_imageblock BackdropTile *texel = tile.data(local);
    texel->color = backdropComputeColor(origin + local, source, destination, bound, header, quads, taps);
    threadgroup_barrier(mem_flags::mem_threadgroup_imageblock);
    if (local.x == 0 && local.y == 0) {
        destination.write(tile.slice(texel->color), origin);
    }
}

kernel void backdropCaptureComputeTileHalfKernel(
    imageblock<BackdropTileHalf, imageblock_layout_explicit> tile,
    ushort2 local [[thread_position_in_threadgroup]],
    ushort2 group [[threadgroup_position_in_grid]],
    texture2d<half> source [[texture(0)]],
    texture2d<half, access::read_write> destination [[texture(1)]],
    sampler bound [[sampler(0)]],
    constant BackdropComputeHeader &header [[buffer(0)]],
    constant BackdropQuadParams *quads [[buffer(1)]],
    constant BackdropDownsampleParams &taps [[buffer(2)]]
) {
    const ushort2 origin = ushort2(header.originX, header.originY) + group * 32;
    threadgroup_imageblock BackdropTileHalf *texel = tile.data(local);
    texel->color = backdropComputeColor(origin + local, source, destination, bound, header, quads, taps);
    threadgroup_barrier(mem_flags::mem_threadgroup_imageblock);
    if (local.x == 0 && local.y == 0) {
        destination.write(tile.slice(texel->color), origin);
    }
}
