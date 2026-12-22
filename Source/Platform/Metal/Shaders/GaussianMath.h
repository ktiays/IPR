//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <metal_stdlib>

namespace ipr {
namespace shader {
using namespace metal;

constant constexpr float kInverseSqrt2 = 0.70710678f;

// Rational approximation to the complementary error function erfc(x) (Abramowitz & Stegun 7.1.26,
// maximum absolute error < 1.5e-7).
static inline float complementaryErrorApprox(float x) {
    const float ax = abs(x);
    const float t = 1.0f / (1.0f + 0.3275911f * ax);
    const float poly =
        ((((1.061405429f * t - 1.453152027f) * t + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t;
    const float tail = poly * exp(-ax * ax);
    return x >= 0.0f ? tail : 2.0f - tail;
}

// Normalized Gaussian CDF falloff over z in [-2, 2]: 1 at z <= -2, 0.5 at z = 0, and 0 at z >= 2.
static inline float gaussianShadowFalloff(float z) {
    const float clamped = clamp(z, -2.0f, 2.0f);
    const float erfMag = 1.0f - complementaryErrorApprox(abs(clamped));
    const float signedErf = clamped >= 0.0f ? erfMag : -erfMag;
    // 1 / (2 * erf(2)) = 0.5023497982
    return saturate(0.5f - 0.5023498f * signedErf);
}

static inline half gaussianShadowFalloffHalf(float z) {
    return half(gaussianShadowFalloff(z));
}

} // namespace shader
} // namespace ipr
