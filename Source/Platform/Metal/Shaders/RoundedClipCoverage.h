//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <metal_stdlib>

#include "ShaderTypes.h"
#include "SDFMath.h"

using namespace metal;
using namespace ipr::shader;

static inline bool pointInsideMaskRegion(float2 q, float4 region) {
    return all(q >= region.xy) && all(q < region.zw);
}

static inline bool pointInsideMaskRegions(float2 q, constant RoundedClipData &clip) {
    const uint count = clip.maskRegionInfo;
    if (count == 0u) {
        return false;
    }
    return pointInsideMaskRegion(q, clip.maskRegions[0])
        || (count > 1u && pointInsideMaskRegion(q, clip.maskRegions[1]))
        || (count > 2u && pointInsideMaskRegion(q, clip.maskRegions[2]))
        || (count > 3u && pointInsideMaskRegion(q, clip.maskRegions[3]));
}

static inline float unevenCornerCoverage(
    float2 q,
    constant RoundedClipData &clip,
    uint corner,
    float2 sign,
    float2 pixelFootprint
) {
    const float2 expandedRadius = kContinuousCornerExpansion * max(float2(clip.radii[corner]), 0.5f * pixelFootprint);
    const float2 u = max((sign * q - clip.bounds.zw + expandedRadius) / expandedRadius, 0.0f);
    const float largest = max(u.x, u.y);
    const float tau = largest > 0.0f ? saturate(min(u.x, u.y) / largest) : 0.0f;
    const float continuous = (length(u) + 1.0f) - 1.0f / (1.0f - tau * tau * continuousCornerQuartic(tau));
    const float circular = continuousCornerCircularRadius(u);
    const float weight = u.y > u.x ? clip.blendX[corner] : clip.blendY[corner];
    const float field = mix(continuous, circular, weight) - 1.0f;
    const float footprint = max(fwidth(field + 1.0f), 1e-4f);
    return saturate(0.5f - field / footprint);
}

static inline float unevenContinuousCoverage(float2 q, constant RoundedClipData &clip) {
    const float2 pixelFootprint = fwidth(q);
    float coverage = unevenCornerCoverage(q, clip, 0u, float2(-1.0f, -1.0f), pixelFootprint);
    coverage = min(coverage, unevenCornerCoverage(q, clip, 1u, float2(-1.0f, 1.0f), pixelFootprint));
    coverage = min(coverage, unevenCornerCoverage(q, clip, 2u, float2(1.0f, 1.0f), pixelFootprint));
    coverage = min(coverage, unevenCornerCoverage(q, clip, 3u, float2(1.0f, -1.0f), pixelFootprint));
    return coverage;
}

// One rounded clip's coverage at `p`. `AllowsContinuous` false compiles out the continuous branch
// for clips known to be circular while keeping identical arithmetic for active paths.
template <bool AllowsContinuous>
static inline float roundedClipTerm(float2 p, constant RoundedClipData &clip) {
    const float2 q = (p - clip.bounds.xy) * clip.scale;
    if (AllowsContinuous && clip.continuous && any(clip.radii != clip.radii.x)) {
        const float coverage = unevenContinuousCoverage(q, clip);
        return pointInsideMaskRegions(q, clip) ? 1.0f : coverage;
    }
    const uint corner = q.x > 0.0f ? (q.y > 0.0f ? 2u : 3u) : (q.y > 0.0f ? 1u : 0u);
    const float radius = clip.radii[corner];
    const float2 blend = float2(clip.blendX[corner], clip.blendY[corner]);
    const bool useContinuous = AllowsContinuous && clip.continuous && radius > 0.0f && !all(blend >= 1.0f);
    const float value = useContinuous
        ? continuousBoxValue(q, clip.bounds.zw, radius, blend)
        : sdgBox(q, clip.bounds.zw, float4(radius)).x;
    const float footprint = max(fwidth(value), 1e-6f);
    if (pointInsideMaskRegions(q, clip)) {
        return 1.0f;
    }
    return saturate(0.5f - value / footprint);
}

static float roundedClipCoverage(float2 p, constant RoundedClipData *clips, uint count) {
    float coverage = 1.0f;
    for (uint index = 0; index < count; ++index) {
        coverage *= roundedClipTerm<true>(p, clips[index]);
    }
    return coverage;
}
