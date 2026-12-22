//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//


#pragma METAL fp math_mode(safe)

#include <metal_stdlib>

#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;

// Texel `p` of the source: the input at the target pixel `targetOrigin + p - anchor`'s centre, through the
// input's region; transparent at or beyond `targetSize` and outside the input.
kernel void blurSourceCopyKernel(
    texture2d<half, access::sample> input [[texture(0)]],
    texture2d<half, access::write> target [[texture(1)]],
    sampler inputSampler [[sampler(0)]],
    constant BlurSourceCopyUniforms &copy [[buffer(0)]],
    uint2 gid [[thread_position_in_grid]]
) {
    if (gid.x >= target.get_width() || gid.y >= target.get_height()) {
        return;
    }
    const int2 p = int2(gid);
    if (any(p >= copy.targetSize)) {
        target.write(half4(0.0h), gid);
        return;
    }
    const float2 local = inputLocal(copy.input, float2(p + copy.targetOrigin - copy.anchor) + 0.5);
    if (any(local < 0.0) || any(local >= 1.0)) {
        target.write(half4(0.0h), gid);
        return;
    }
    const float2 size = float2(input.get_width(), input.get_height());
    target.write(input.sample(inputSampler, inputUV(copy.input, local, size)), gid);
}
