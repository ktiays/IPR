//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <metal_stdlib>
#include "ShaderTypes.h"
#include "SDFMath.h"

using namespace metal;
using namespace ipr::shader;

template <typename T>
static inline float3 sdfCornerT(float2 p, float2 halfSize, float radius, float2 blend) {
    using T2 = vec<T, 2>;
    const float r = abs(radius);
    const float extent = r * kContinuousCornerExpansion;
    const float inset = mix(extent, r, max(blend.x, blend.y));
    const float2 innerOffset = p - halfSize + inset;

    const float2 u = max(float2(0.0f), (p - halfSize + extent) / extent);
    const float radialLength = length(u);
    const float hi = max(u.x, u.y);
    const float lo = min(u.x, u.y);
    const float t = hi > 0.0f ? saturate(lo / hi) : 0.0f;
    const float continuous =
        radialLength + 1.0f - 1.0f / (1.0f - t * t * saturate(radialLength) * continuousCornerQuartic(t));
    const float circular = continuousCornerCircularRadius(u);

    const float alongX = mix(continuous, circular, blend.x);
    const float alongY = mix(continuous, circular, blend.y);
    const float side = u.y > u.x ? 1.0f : -1.0f;
    const float radialValue = mix(alongX, alongY, saturate(0.5f - side + side * t)) - 1.0f;

    const float2 outside = max(float2(0.0f), innerOffset);
    const float outsideSquared = dot(outside, outside);
    T2 gradient = innerOffset.x > innerOffset.y ? T2(T(1), T(0)) : T2(T(0), T(1));
    if (outsideSquared > 0.0f) {
        const T2 unitNormal = T2(outside * rsqrt(outsideSquared));
        if (T(unitNormal.x + unitNormal.y) > T(0)) {
            gradient = unitNormal;
        }
    }
    const T distance = min(max(T(innerOffset.x), T(innerOffset.y)), T(0)) + T(extent * radialValue);
    return float3(float(distance), float2(gradient));
}

static inline float3 sdfCorner(float2 p, float2 halfSize, float radius, float2 blend) {
    return sdfCornerT<half>(p, halfSize, radius, blend);
}

template <typename T>
static inline float3 sdfBoxT(float2 p, float2 halfSize) {
    using T2 = vec<T, 2>;
    const T2 edgeOffset = T2(abs(p) - halfSize);
    const float2 quadrantSign = float2(p.x >= 0.0f ? 1.0f : -1.0f, p.y >= 0.0f ? 1.0f : -1.0f);
    const float2 axis = edgeOffset.x > edgeOffset.y ? float2(1.0f, 0.0f) : float2(0.0f, 1.0f);
    return float3(float(max(edgeOffset.x, edgeOffset.y)), axis * quadrantSign);
}

static inline float3 sdfBox(float2 p, float2 halfSize) {
    return sdfBoxT<half>(p, halfSize);
}

template <typename T>
static inline float3 evaluatePerCornerSDF(float2 p, float2 halfSize, float4 radii) {
    // Radii order: (+x, +y), (-x, +y), (+x, -y), (-x, -y); negative radii denote continuous corners.
    const float4 edgeMeans =
        (float4(radii.x, radii.y, radii.w, radii.x) + float4(radii.y, radii.w, radii.z, radii.z)) * 0.5f;
    const float4 sideBlends = select(
        float4(1.0f),
        saturate((kContinuousCornerExpansion + float4(halfSize, halfSize) / edgeMeans) * kContinuousCornerBlendScale),
        edgeMeans < 0.0f
    );
    const float2 reflections[4] = {
        float2(1.0f, 1.0f),
        float2(-1.0f, 1.0f),
        float2(1.0f, -1.0f),
        float2(-1.0f, -1.0f),
    };
    const float2 cornerBlends[4] = {
        float2(sideBlends.x, sideBlends.w),
        float2(sideBlends.x, sideBlends.y),
        float2(sideBlends.z, sideBlends.w),
        float2(sideBlends.z, sideBlends.y),
    };
    float3 best = sdfCornerT<T>(p, halfSize, radii.x, cornerBlends[0]);
    for (int quadrant = 1; quadrant < 4; ++quadrant) {
        const float2 reflectSign = reflections[quadrant];
        const float3 candidate = sdfCornerT<T>(p * reflectSign, halfSize, radii[quadrant], cornerBlends[quadrant]);
        if (candidate.x > best.x) {
            best = float3(candidate.x, candidate.yz * reflectSign);
        }
    }
    return best;
}

template <typename T>
static inline float4 sdfElementTexelT(
    float2 p,
    float2 halfSize,
    float4 radii,
    float2 blend,
    bool perCorner,
    float ovalization,
    float4 gradientMatrix,
    bool box = false
) {
    using T2 = vec<T, 2>;
    float3 sample;
    if (box) {
        sample = sdfBoxT<T>(p, halfSize);
    } else if (!perCorner) {
        sample = sdfCornerT<T>(abs(p), halfSize, radii.x, blend);
        sample.yz *= float2(p.x >= 0.0f ? 1.0f : -1.0f, p.y >= 0.0f ? 1.0f : -1.0f);
    } else {
        sample = evaluatePerCornerSDF<T>(p, halfSize, radii);
    }

    const float2 ellipse = float2(p.x, halfSize.x * p.y / max(halfSize.y, 1e-6f));
    const float ellipseLenSq = dot(ellipse, ellipse);
    const float2 radial = ellipseLenSq > 0.0f ? ellipse * rsqrt(ellipseLenSq) : sample.yz;
    const T2 blended = mix(T2(sample.yz), T2(radial), T(ovalization));
    const float blendedLenSq = dot(float2(blended), float2(blended));
    const float2 direction = blendedLenSq > 0.0f ? float2(blended) * rsqrt(blendedLenSq) : sample.yz;
    const T2 gradient = T2(dot(direction, gradientMatrix.xy), dot(direction, gradientMatrix.zw));
    return float4(sample.x, float2(gradient), 1.0f);
}

static inline float4 sdfElementTexel(
    float2 p,
    float2 halfSize,
    float4 radii,
    float2 blend,
    bool perCorner,
    float ovalization,
    float4 gradientMatrix,
    bool box = false
) {
    return sdfElementTexelT<half>(p, halfSize, radii, blend, perCorner, ovalization, gradientMatrix, box);
}

// C^2 cubic polynomial smooth-min modulated by chord-based normal opposition sin^2(theta / 2),
// calibrated with k = 1.5 * k_eff so the bridge depth at d_a == d_b equals k_eff / 4.
static inline float4 sdfUnion(float4 source, float4 destination, float smoothness) {
    if (destination.w < 0.5f) {
        return float4(source.xyz, 1.0f);
    }
    const float2 normalDiff = source.yz - destination.yz;
    const float opposition = min(1.0f, 0.25f * dot(normalDiff, normalDiff));
    const float k = 1.5f * smoothness * opposition;
    if (k <= 1e-5f) {
        return source.x <= destination.x ? float4(source.xyz, 1.0f) : float4(destination.xyz, 1.0f);
    }
    const float h = max(k - abs(source.x - destination.x), 0.0f) / k;
    const float distance = min(source.x, destination.x) - (1.0f / 6.0f) * k * h * h * h;
    const float halfH2 = 0.5f * h * h;
    const float sourceWeight = source.x <= destination.x ? (1.0f - halfH2) : halfH2;
    return float4(distance, mix(destination.yz, source.yz, sourceWeight), 1.0f);
}

// C^2 cubic polynomial smooth-max for subtraction modulated by opposing normal alignment.
static inline float4 sdfSubtraction(float4 source, float4 destination, float smoothness) {
    if (destination.w < 0.5f) {
        return float4(0.0f);
    }
    const float cutDistance = -source.x;
    const float2 cutGradient = -source.yz;
    const float2 normalSum = source.yz + destination.yz;
    const float opposition = min(1.0f, 0.25f * dot(normalSum, normalSum));
    const float k = 1.5f * smoothness * opposition;
    if (k <= 1e-5f) {
        return destination.x >= cutDistance ? float4(destination.xyz, 1.0f) : float4(cutDistance, cutGradient, 1.0f);
    }
    const float h = max(k - abs(destination.x - cutDistance), 0.0f) / k;
    const float distance = max(destination.x, cutDistance) + (1.0f / 6.0f) * k * h * h * h;
    const float halfH2 = 0.5f * h * h;
    const float destWeight = destination.x >= cutDistance ? (1.0f - halfH2) : halfH2;
    return float4(distance, mix(cutGradient, destination.yz, destWeight), 1.0f);
}

static inline float4 sdfFieldTexel(
    SDFFieldInput field,
    texture2d<float, access::sample> surface,
    sampler fieldSampler,
    float2 pixel
) {
    if (field.inlined != 0) {
        const float2 p = float2(dot(field.elementMatrix.xz, pixel), dot(field.elementMatrix.yw, pixel)) +
                         field.elementOffset;
        return sdfElementTexel(
            p,
            field.halfSize,
            field.radii,
            field.blend,
            field.perCorner != 0,
            field.ovalization,
            field.gradientMatrix
        );
    }
    const float2 position =
        mix(field.atlasRectPx.xy,
            field.atlasRectPx.zw,
            (pixel - field.frameMin) / (field.frameMax - field.frameMin));
    const float2 size = float2(surface.get_width(), surface.get_height());
    const float2 clamped = clamp(position, field.sampleRectPx.xy + 0.5f, field.sampleRectPx.zw - 0.5f);
    return surface.sample(fieldSampler, clamped / size);
}
