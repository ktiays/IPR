//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Shared math, continuous-corner geometry, and coordinate helpers
// prepended to every WebGL 2 shader program.

const float kInverseSqrt2 = 0.70710678;

const float kContinuousCornerExpansion = 1.516390;
const float kContinuousCornerInset = kContinuousCornerExpansion - 1.0;
const float kContinuousCornerInverseExpansion = 1.0 / kContinuousCornerExpansion;
const float kContinuousCornerCircularOffset = 1.0 - kContinuousCornerInverseExpansion;
const float kContinuousCornerBlendScale = 1.0 / kContinuousCornerInset;

float saturate(float v) {
    return clamp(v, 0.0, 1.0);
}

vec2 saturate(vec2 v) {
    return clamp(v, vec2(0.0), vec2(1.0));
}

vec3 saturate(vec3 v) {
    return clamp(v, vec3(0.0), vec3(1.0));
}

vec4 saturate(vec4 v) {
    return clamp(v, vec4(0.0), vec4(1.0));
}

float fma(float a, float b, float c) {
    return a * b + c;
}

vec2 fma(vec2 a, vec2 b, vec2 c) {
    return a * b + c;
}

vec3 fma(vec3 a, vec3 b, vec3 c) {
    return a * b + c;
}

vec4 fma(vec4 a, vec4 b, vec4 c) {
    return a * b + c;
}

bool finiteValue(float value) {
    return (floatBitsToUint(value) & 0x7f800000u) != 0x7f800000u;
}

bool finite2(vec2 value) {
    return finiteValue(value.x) && finiteValue(value.y);
}

float continuousCornerQuartic(float t) {
    return (((-0.5398552 * t + 1.8142069) * t - 1.9336953) * t + 0.3369532) * t + 0.4460091;
}

float continuousCornerCircularRadius(vec2 u) {
    vec2 circular = max(kContinuousCornerExpansion * u - kContinuousCornerInset, vec2(0.0));
    return kContinuousCornerInverseExpansion * length(circular) + kContinuousCornerCircularOffset;
}

float continuousCornerCircularSignedOffset(vec2 u) {
    vec2 circular = max(kContinuousCornerExpansion * u - kContinuousCornerInset, vec2(0.0));
    return kContinuousCornerInverseExpansion * (length(circular) - 1.0);
}

// Rational approximation to erfc(x) (Abramowitz & Stegun 7.1.26).
float complementaryErrorApprox(float x) {
    float ax = abs(x);
    float t = 1.0 / (1.0 + 0.3275911 * ax);
    float poly =
        ((((1.061405429 * t - 1.453152027) * t + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t;
    float tail = poly * exp(-ax * ax);
    return x >= 0.0 ? tail : 2.0 - tail;
}

// Normalized Gaussian CDF falloff over z in [-2, 2]: 1 at z <= -2, 0.5 at z = 0, and 0 at z >= 2.
float gaussianShadowFalloff(float z) {
    float clamped = clamp(z, -2.0, 2.0);
    float erfMag = 1.0 - complementaryErrorApprox(abs(clamped));
    float signedErf = clamped >= 0.0 ? erfMag : -erfMag;
    return saturate(0.5 - 0.5023498 * signedErf);
}

// Clip-space position adjusted to top-left offscreen texture orientation.
vec4 iprPosition(vec4 position) {
    return vec4(position.x, -position.y, position.z, position.w);
}

// Four-vertex triangle strip over the unit square.
vec2 stripCorner(int index) {
    return vec2(float(index & 1), float((index >> 1) & 1));
}
