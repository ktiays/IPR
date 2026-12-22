//
//  Created by ktiays on 2026/9/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma METAL fp math_mode(safe)

#include <metal_stdlib>
#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;

fragment float4 displacementMapFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float> input [[texture(0)]],
    texture2d<float> map [[texture(1)]],
    sampler linearSampler [[sampler(0)]],
    constant DisplacementMapUniforms &u [[buffer(0)]]
) {
    float2 p = in.position.xy;
    if (!u.hasMap || any(p < u.mapFrameMin) || any(p >= u.mapFrameMax)) {
        return float4(0);
    }
    float2 mapLocal = (p - u.mapFrameMin) / (u.mapFrameMax - u.mapFrameMin);
    float2 mapUV = mix(u.mapAtlasRect.xy, u.mapAtlasRect.zw, mapLocal);
    mapUV = clampUVToSampleRect(mapUV, u.mapSampleRect, float2(map.get_width(), map.get_height()));
    float4 displacement = map.sample(linearSampler, mapUV);
    if (!all(isfinite(displacement.rgb)) || displacement.b < 1.0f / 255) {
        return float4(0);
    }
    float2 samplePosition = p + u.amount * clamp(displacement.rg, -1.0f, 1.0f);
    float2 size = float2(input.get_width(), input.get_height());
    return input.sample(linearSampler, inputUV(u.input, inputLocal(u.input, samplePosition), size)) * saturate(displacement.b);
}
