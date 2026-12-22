//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;

// Schlick's bias for a gain strictly between 0 and 1: the denominator stays positive on [0, 1].
static inline float smoothThresholdBias(float x, float k) {
    return x / (k * (1.0 - x) + 1.0);
}

// Schlick's gain of the alpha's position `t` in the range: a straight line at one half, a hard
// step at the middle at zero, and at one the constant one half inside the range with zero at
// its ends (avoiding 0/0).
static inline float smoothThresholdGain(float t, float amount) {
    if (amount <= 0.0) {
        return t > 0.5 ? 1.0 : 0.0;
    }
    if (amount >= 1.0) {
        return (t > 0.0 && t < 1.0) ? 0.5 : 0.0;
    }
    float k = 1.0 / amount - 2.0;
    return t < 0.5 ? 0.5 * smoothThresholdBias(2.0 * t, k) : 1.0 - 0.5 * smoothThresholdBias(2.0 - 2.0 * t, k);
}

// Paints the premultiplied color scaled by the gain of the texel's alpha position in the range.
// Pixels outside the input frame are transparent input, which a range starting below zero still
// paints. An empty range (`inverseRange` of zero) paints nothing.
fragment float4 alphaSmoothThresholdFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> input [[texture(0)]],
    sampler textureSampler [[sampler(0)]],
    constant AlphaSmoothThresholdUniforms &u [[buffer(0)]]
) {
    float alpha = sampleInput(input, textureSampler, u.input, in.position.xy).a;
    float t = saturate((alpha - u.start) * u.inverseRange);
    return u.color * smoothThresholdGain(t, u.amount);
}
