//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "ShaderTypes.h"
#include "RoundedClipCoverage.h"

using namespace metal;
using namespace ipr::shader;

static float edgeAntialiasingCoverage(float2 p, float2 size, float4 edges, float2 footprint) {
    float2 extent = 0.5f * max(footprint, float2(1e-6f));
    float2 low = p - extent;
    float2 high = p + extent;
    float2 minEdge = float2(edges.x >= 0.0f ? edges.x : -INFINITY, edges.y >= 0.0f ? edges.y : -INFINITY);
    float2 maxEdge = float2(edges.z >= 0.0f ? size.x - edges.z : INFINITY, edges.w >= 0.0f ? size.y - edges.w : INFINITY);
    float2 covered = saturate((min(high, maxEdge) - max(low, minEdge)) / (2.0f * extent));
    return covered.x * covered.y;
}

static inline float compositeCoverage(VertexOut in, constant RoundedClipData *clips) {
    const float2 t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    const float2 local = t * in.localSize;
    const float2 footprint = fwidth(local);
    float coverage = roundedClipCoverage(local, clips + in.clipOffset, in.clipCount);
    if (any(in.edgeCoverage >= 0.0f)) {
        coverage *= edgeAntialiasingCoverage(local, in.localSize, in.edgeCoverage, footprint);
    }
    return in.opacity * coverage;
}
