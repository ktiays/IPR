//
//  Created by ktiays on 2026/11/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;

fragment float4 luminanceCurveMapFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> input [[texture(0)]],
    sampler textureSampler [[sampler(0)]],
    constant LuminanceCurveMapUniforms &u [[buffer(0)]]
) {
    const float divisionFloor = 1e-6;
    float4 c = sampleInput(input, textureSampler, u.input, in.position.xy);
    float3 rgb = c.rgb / max(c.a, divisionFloor);
    float l = saturate(dot(rgb, float3(0.2126f, 0.7152f, 0.0722f)));
    float y = saturate(((l * u.coefficients.x + u.coefficients.y) * l + u.coefficients.z) * l + u.coefficients.w);
    rgb = mix(rgb, float3(y), float3(u.amount));
    return float4(rgb * c.a, c.a);
}
