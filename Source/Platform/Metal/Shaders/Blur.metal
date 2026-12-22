//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma METAL fp math_mode(fast)

#include <metal_stdlib>

#include "ShaderTypes.h"

using namespace metal;
using ipr::shader::BlurKeptSourceVertex;
using ipr::shader::BlurKeptSourceVertexUniforms;
using ipr::shader::BlurPassFragmentUniforms;
using ipr::shader::BlurPassVertex;
using ipr::shader::BlurPassVertexUniforms;
using ipr::shader::BlurRenderFragmentUniforms;
using ipr::shader::BlurSurroundUniforms;

struct BlurPassOut {
    float4 position [[position]];
    float2 texcoord0;
};

struct BlurKeptSourceOut {
    float4 position [[position]];
    float2 texcoord0;
    float2 texcoord1;
};

namespace {

static inline bool pointInsideQuad(float2 position, float4 quad) {
    return all(position >= quad.xy) && all(position < quad.zw);
}

static inline float kernelWeight(constant BlurRenderFragmentUniforms &u, int index) {
    return u.weight[index / 4][index % 4];
}

} // namespace

vertex BlurPassOut blurPassVertex(
    uint vertexID [[vertex_id]],
    const device BlurPassVertex *vertices [[buffer(0)]],
    constant BlurPassVertexUniforms &u [[buffer(1)]]
) {
    const BlurPassVertex v = vertices[vertexID];
    BlurPassOut out;
    out.position = float4(u.projection.xy * v.position + u.projection.zw, 0.0f, 1.0f);
    out.texcoord0 = u.textureScale * v.texcoord;
    return out;
}

vertex BlurKeptSourceOut blurKeptSourceVertex(
    uint vertexID [[vertex_id]],
    const device BlurKeptSourceVertex *vertices [[buffer(0)]],
    constant BlurKeptSourceVertexUniforms &u [[buffer(1)]]
) {
    const BlurKeptSourceVertex v = vertices[vertexID];
    BlurKeptSourceOut out;
    out.position = float4(u.projection.xy * v.position + u.projection.zw, 0.0f, 1.0f);
    out.texcoord0 = u.textureScale * v.texcoord;
    out.texcoord1 = u.sourceTextureScale * v.sourceTexcoord;
    return out;
}

fragment float4 singlePassBlurFragment(
    BlurPassOut in [[stage_in]],
    texture2d<float> texture0 [[texture(0)]],
    sampler sampler0 [[sampler(0)]],
    constant BlurPassFragmentUniforms &u [[buffer(0)]]
) {
    float4 sum = float4(0.0f);
    for (int tap = 0; tap < 4; ++tap) {
        sum += texture0.sample(sampler0, in.texcoord0 + u.offset[tap]);
    }
    float4 color = sum * u.weight.x;
    if (u.divide != 0.0f) {
        color /= max(0.001f, color.a);
    }
    color.rgb *= u.edrScale;
    return color;
}

fragment float4 blurSeparableFragment(
    BlurPassOut in [[stage_in]],
    texture2d<float> texture0 [[texture(0)]],
    sampler sampler0 [[sampler(0)]],
    constant BlurRenderFragmentUniforms &u [[buffer(0)]]
) {
    float4 accum = float4(0.0f);
    int weightBase = 0;
    if (u.hasCenter != 0) {
        accum = texture0.sample(sampler0, in.texcoord0) * kernelWeight(u, 0);
        weightBase = 1;
    }
    const int pairs = clamp(u.pairCount, 0, 7);
    for (int index = 0; index < pairs; ++index) {
        const float2 delta = u.offset[index];
        const float4 symmetricSum =
            texture0.sample(sampler0, in.texcoord0 - delta) + texture0.sample(sampler0, in.texcoord0 + delta);
        accum = fma(symmetricSum, float4(kernelWeight(u, weightBase + index)), accum);
    }
    if (u.hasCenter == 0 && u.divide != 0.0f) {
        accum /= max(0.001f, accum.a);
    }
    accum.rgb *= u.edrScale;
    return accum;
}

fragment float4 blurDownsample4Fragment(
    BlurPassOut in [[stage_in]],
    texture2d<float> texture0 [[texture(0)]],
    sampler sampler0 [[sampler(0)]],
    constant BlurRenderFragmentUniforms &u [[buffer(0)]]
) {
    float4 accum = float4(0.0f);
    for (int index = 0; index < 4; ++index) {
        accum = fma(texture0.sample(sampler0, in.texcoord0 + u.offset[index], level(0.0f)), float4(u.weight[0][index]), accum);
    }
    accum.rgb *= u.edrScale;
    return accum;
}

fragment float4 blurDownsample8Fragment(
    BlurPassOut in [[stage_in]],
    texture2d<float> texture0 [[texture(0)]],
    sampler sampler0 [[sampler(0)]],
    constant BlurRenderFragmentUniforms &u [[buffer(0)]]
) {
    constexpr float2 kQuadrants[4] = {
        float2(1.0f, 1.0f),
        float2(1.0f, -1.0f),
        float2(-1.0f, 1.0f),
        float2(-1.0f, -1.0f),
    };
    float4 accum = float4(0.0f);
    for (int q = 0; q < 4; ++q) {
        for (int index = 0; index < 4; ++index) {
            const float2 delta = u.offset[index] * kQuadrants[q];
            accum = fma(texture0.sample(sampler0, in.texcoord0 + delta, level(0.0f)), float4(0.0625f), accum);
        }
    }
    accum.rgb *= u.edrScale;
    return accum;
}

fragment float4 blurUpsampleFragment(
    BlurPassOut in [[stage_in]],
    texture2d<float> texture0 [[texture(0)]],
    sampler sampler0 [[sampler(0)]]
) {
    return texture0.sample(sampler0, in.texcoord0);
}

fragment float4 blurUnpremultipliedUpsampleFragment(
    BlurPassOut in [[stage_in]],
    texture2d<float> texture0 [[texture(0)]],
    sampler sampler0 [[sampler(0)]]
) {
    const float4 c = texture0.sample(sampler0, in.texcoord0);
    return float4(c.rgb / max(c.a, 1e-6f), 1.0f);
}

fragment float4 blurShadowUpsampleFragment(
    BlurPassOut in [[stage_in]],
    texture2d<float> texture0 [[texture(0)]],
    sampler sampler0 [[sampler(0)]],
    constant float4 &color [[buffer(0)]]
) {
    return color * texture0.sample(sampler0, in.texcoord0).a;
}

fragment float4 blurInverseShadowUpsampleFragment(
    BlurPassOut in [[stage_in]],
    texture2d<float> texture0 [[texture(0)]],
    sampler sampler0 [[sampler(0)]],
    constant BlurSurroundUniforms &u [[buffer(0)]]
) {
    if (!pointInsideQuad(in.position.xy, u.quad)) {
        return u.color;
    }
    return u.color * (1.0f - texture0.sample(sampler0, in.texcoord0).a);
}

fragment float4 blurKeptSourceUpsampleFragment(
    BlurKeptSourceOut in [[stage_in]],
    texture2d<float> texture0 [[texture(0)]],
    texture2d<float> texture1 [[texture(1)]],
    sampler sampler0 [[sampler(0)]],
    sampler sampler1 [[sampler(1)]],
    constant float4 &color [[buffer(0)]]
) {
    return color * texture0.sample(sampler0, in.texcoord0).a * (1.0f - texture1.sample(sampler1, in.texcoord1).a);
}

fragment float4 blurFieldResolveFragment(
    BlurPassOut in [[stage_in]],
    texture2d<float> texture0 [[texture(0)]],
    sampler sampler0 [[sampler(0)]]
) {
    const float4 sampleColor = texture0.sample(sampler0, in.texcoord0);
    if (sampleColor.a < 0.5f) {
        discard_fragment();
    }
    const float2 normal = normalize(float2(sampleColor.g, sampleColor.b));
    return float4(sampleColor.r / sampleColor.a, normal.x, normal.y, 1.0f);
}

fragment float4 blurClearEdgeFragment(BlurPassOut in [[stage_in]]) {
    return float4(0.0f);
}
