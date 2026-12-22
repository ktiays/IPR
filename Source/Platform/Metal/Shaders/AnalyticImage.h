//
//  Created by ktiays on 2026/10/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <metal_stdlib>
#include "SDFMath.h"

using namespace metal;

static inline half circleImageCoverage(float2 uv) {
    const float radius = length(uv);
    return half(saturate((1.0f - radius) / max(fwidth(radius), 1e-4f) + 0.5f));
}

static inline half supercircleImageCoverage(float2 uv, float2 blend) {
    const float2 p = abs(uv);
    const float largest = max(p.x, p.y);
    const float t = largest > 0.0f ? saturate(min(p.x, p.y) / largest) : 0.0f;
    const float continuous = length(p) + 1.0f - 1.0f / (1.0f - t * t * continuousCornerQuartic(t));
    const float circular = continuousCornerCircularRadius(p);
    const float weight = p.y > p.x ? blend.x : blend.y;
    const float distance = mix(continuous, circular, weight) - 1.0f;
    const float width = max(fwidth(distance + 1.0f), 1e-4f);
    return half(saturate(0.5f - distance / width));
}
