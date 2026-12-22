//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include <metal_stdlib>
using namespace metal;

// Continuous corner geometry: symmetric 20-degree G^2/G^3 cubic-Bezier shoulders joined to a
// central 50-degree circular arc of radius 0.90 * R (expansion ratio E = 1.516390, exact circular
// 45-degree apex), approximated in 1 / rho(t) = 1 - t^2 * Q(t) by a constrained least-squares
// quartic Q(t) preserving the exact apex, C^1 symmetry, and circular curvature at 45 degrees.
constant constexpr float kContinuousCornerExpansion = 1.516390f;
constant constexpr float kContinuousCornerInset = kContinuousCornerExpansion - 1.0f;
constant constexpr float kContinuousCornerInvExpansion = 1.0f / kContinuousCornerExpansion;
constant constexpr float kContinuousCornerCircularOffset = 1.0f - kContinuousCornerInvExpansion;
constant constexpr float kContinuousCornerBlendScale = 1.0f / kContinuousCornerInset;

static inline float continuousCornerQuartic(float t) {
    return (((-0.5398552f * t + 1.8142069f) * t - 1.9336953f) * t + 0.3369532f) * t + 0.4460091f;
}

static inline float continuousCornerCircularOffset(float2 u) {
    const float2 local = max(kContinuousCornerExpansion * u - kContinuousCornerInset, 0.0f);
    return length(local) * kContinuousCornerInvExpansion - kContinuousCornerInvExpansion;
}

static inline float continuousCornerCircularRadius(float2 u) {
    const float2 local = max(kContinuousCornerExpansion * u - kContinuousCornerInset, 0.0f);
    return length(local) * kContinuousCornerInvExpansion + kContinuousCornerCircularOffset;
}

static inline float2 radialDirection(float2 q, float d) {
    return d > 0.0f ? q / d : float2(0.0f);
}

// Unified rounded box signed distance and gradient with per-corner radii:
// (topLeft, bottomLeft, bottomRight, topRight) relative to center (Y down).
inline float3 sdgBox(float2 p, float2 halfSize, float4 radii) {
    const float2 sideRadii = p.x > 0.0f ? radii.wz : radii.xy;
    const float r = p.y > 0.0f ? sideRadii.y : sideRadii.x;
    const float2 edgeDelta = abs(p) - (halfSize - r);
    const float2 quadrantSign = float2(p.x < 0.0f ? -1.0f : 1.0f, p.y < 0.0f ? -1.0f : 1.0f);
    const float innerDistance = max(edgeDelta.x, edgeDelta.y);
    const float2 outside = max(edgeDelta, 0.0f);
    const float outsideLength = precise::sqrt(dot(outside, outside));
    const float2 normal = innerDistance > 0.0f
        ? radialDirection(outside, outsideLength)
        : (edgeDelta.x > edgeDelta.y ? float2(1.0f, 0.0f) : float2(0.0f, 1.0f));
    return float3((innerDistance > 0.0f ? outsideLength : innerDistance) - r, quadrantSign * normal);
}

// Fill-only continuous rounded-box implicit field; screen derivatives are taken after control flow
// converges in the fragment caller.
inline float continuousBoxValue(float2 p, float2 halfSize, float radius, float2 blend) {
    const float expandedRadius = kContinuousCornerExpansion * radius;
    const float2 cornerOffset = abs(p) - halfSize + expandedRadius;
    if (min(cornerOffset.x, cornerOffset.y) <= 0.0f) {
        return max(cornerOffset.x, cornerOffset.y) - expandedRadius;
    }
    const float2 u = cornerOffset / expandedRadius;
    const float t = min(u.x, u.y) / max(u.x, u.y);
    const float invRho = 1.0f - t * t * continuousCornerQuartic(t);
    float value = length(u) - 1.0f / invRho;
    const float weight = u.y > u.x ? blend.x : blend.y;
    if (weight > 0.0f) {
        value = mix(value, continuousCornerCircularOffset(u), weight);
    }
    return expandedRadius * value;
}
