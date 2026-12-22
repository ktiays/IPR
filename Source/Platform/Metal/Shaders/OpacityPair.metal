//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;

fragment float4 opacityPairFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> input [[texture(0)]],
    sampler textureSampler [[sampler(0)]],
    constant OpacityPairUniforms &u [[buffer(0)]]
) {
    float4 color = sampleInput(input, textureSampler, u.input, in.position.xy);
    if (u.amount > u.transparentAmount) {
        return float4(0.0);
    }
    return color * ((1.0 - u.amount) / (1.0 - u.amount * color.a));
}
