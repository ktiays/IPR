//
//  Created by ktiays on 2026/11/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;

// W3C Compositing Level 1 self-Overlay blend over straight RGB color `c`, composited with
// source alpha `dstAlpha * boostOpacity` over backdrop `(c, dstAlpha)`.
static inline float4 selfOverlayBoost(float4 base, float boostOpacity) {
    if (boostOpacity <= 0.0f || base.a <= 1e-6f) {
        return base;
    }
    const float dstAlpha = base.a;
    const float srcAlpha = dstAlpha * boostOpacity;
    const float3 straight = base.rgb / dstAlpha;
    const float3 darkBranch = 2.0f * straight * straight;
    const float3 lightBranch = 1.0f - 2.0f * (1.0f - straight) * (1.0f - straight);
    const float3 blended = mix(darkBranch, lightBranch, step(0.5f, straight));
    const float outAlpha = srcAlpha + dstAlpha * (1.0f - srcAlpha);
    const float unblendedWeight = dstAlpha * (1.0f - srcAlpha) + srcAlpha * (1.0f - dstAlpha);
    const float3 outRGB = straight * unblendedWeight + blended * (dstAlpha * srcAlpha);
    return float4(outRGB, outAlpha);
}

fragment float4 luminanceColorMapFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> input [[texture(0)]],
    texture2d<float, access::sample> colorMap [[texture(1)]],
    sampler textureSampler [[sampler(0)]],
    constant LuminanceColorMapUniforms &u [[buffer(0)]]
) {
    if (u.hasColorMap == 0u) {
        return float4(0.0f);
    }
    constexpr sampler mapSampler(coord::normalized, address::clamp_to_edge, filter::linear);
    const float4 surface = sampleInput(input, textureSampler, u.input, in.position.xy);
    const float luma = dot(surface.rgb, float3(0.2126f, 0.7152f, 0.0722f));
    const float mapped = colorMap.sample(mapSampler, float2(luma, 0.5f)).r;
    const float4 tint = saturate(float4(float3(mapped), 1.0f) + u.addColor) * u.amount;
    const float4 base = tint + surface * (1.0f - tint.a);
    return selfOverlayBoost(base, u.overlayOpacity);
}
