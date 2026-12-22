//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>
using namespace metal;

float4 region(texture2d<float, access::sample> texture, float2 point, float4 frame, float4 uv, float4 sampleRect) {
    if (any(frame.zw <= 0) || any(point < frame.xy) || any(point >= frame.xy + frame.zw)) return 0;
    float2 coord = uv.xy + (point - frame.xy) / frame.zw * uv.zw;
    float2 halfTexel = 0.5 / float2(texture.get_width(), texture.get_height());
    coord = clamp(coord, sampleRect.xy + halfTexel, sampleRect.xy + sampleRect.zw - halfTexel);
    constexpr sampler s(coord::normalized, address::clamp_to_edge, filter::linear);
    return texture.sample(s, coord);
}

kernel void labTint(texture2d<float, access::sample> input [[texture(0)]],
                    texture2d<float, access::sample> source [[texture(1)]],
                    texture2d<float, access::write> output [[texture(2)]],
                    constant float4 *p [[buffer(0)]], uint2 gid [[thread_position_in_grid]]) {
    if (gid.x >= uint(p[7].y) || gid.y >= uint(p[7].z)) return;
    float2 point = (float2(gid) + 0.5) / p[7].x;
    float4 color = region(input, point, p[0], p[1], p[2]) * p[8].x;
    if (p[7].w > 0) {
        float4 overlay = region(source, point, p[3], p[4], p[5]) * p[8].y;
        color = overlay + color * (1 - overlay.a);
    }
    color *= float4(p[6].rgb * p[6].a, p[6].a);
    output.write(color, gid);
}
