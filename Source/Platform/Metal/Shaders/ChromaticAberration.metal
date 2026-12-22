//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma METAL fp math_mode(safe)

#include <metal_stdlib>
#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;

static inline bool sampleShiftedChannel(
    texture2d<float> input,
    sampler linearSampler,
    constant ChromaticAberrationUniforms &u,
    float2 position,
    float2 offset,
    float2 textureSize,
    thread float4 &sampleOut
) {
    float2 readPos = position - offset;
    const float2 minCenter = u.bounds.xy + 0.5f;
    const float2 maxCenter = u.bounds.zw - 0.5f;
    const bool inside = all(readPos >= minCenter) && all(readPos <= maxCenter);
    if (u.extendsEdges != 0) {
        readPos = clamp(readPos, minCenter, maxCenter);
    } else if (!inside) {
        return false;
    }
    sampleOut = input.sample(linearSampler, inputUV(u.input, inputLocal(u.input, readPos), textureSize));
    return true;
}

fragment float4 chromaticAberrationFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float> input [[texture(0)]],
    sampler linearSampler [[sampler(0)]],
    constant ChromaticAberrationUniforms &u [[buffer(0)]]
) {
    const float2 position = in.position.xy;
    const float2 boundsMin = u.bounds.xy;
    const float2 boundsMax = u.bounds.zw;
    const float2 minOffset = min(min(u.redOffset, u.greenOffset), min(u.blueOffset, float2(0.0f)));
    const float2 maxOffset = max(max(u.redOffset, u.greenOffset), max(u.blueOffset, float2(0.0f)));
    if (any(boundsMax <= boundsMin) || any(position < boundsMin + minOffset) ||
        any(position >= boundsMax + maxOffset) || any(position < u.domain.xy) || any(position >= u.domain.zw)) {
        return float4(0.0f);
    }

    const float2 textureSize = float2(input.get_width(), input.get_height());
    const float2 channelOffsets[3] = {u.redOffset, u.greenOffset, u.blueOffset};
    float3 straightRGB = float3(0.0f);
    float alphaSum = 0.0f;
    for (uint channel = 0; channel < 3; ++channel) {
        float4 sampleColor;
        if (sampleShiftedChannel(input, linearSampler, u, position, channelOffsets[channel], textureSize, sampleColor)) {
            straightRGB[channel] = sampleColor[channel] / max(sampleColor.a, 1e-6f);
            alphaSum += sampleColor.a;
        }
    }
    const float alpha = alphaSum * (1.0f / 3.0f);
    return float4(straightRGB * alpha, alpha);
}
