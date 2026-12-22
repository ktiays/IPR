//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;

// The fraction of a pixel edge whose linearly interpolated alpha exceeds the threshold, given the
// alpha at the edge's two ends. Equal ends make the edge wholly above or below; an end equal to
// the threshold does not count as above.
static inline float thresholdEdgeAbove(float p, float q, float amount) {
    float hi = max(p, q);
    float lo = min(p, q);
    if (hi == lo) {
        return hi > amount ? 1.0 : 0.0;
    }
    return saturate((hi - amount) / (hi - lo));
}

// The area of the unit pixel above the threshold from its four corner alphas: one corner above
// gives the right triangle at that corner, one corner below the square minus that triangle, two
// adjacent corners above the trapezoid between the crossing edges, and two diagonal corners above
// one half. Each crossing is the linear interpolation along the pixel edge.
static inline float thresholdCoverage(float topLeft, float topRight, float bottomLeft, float bottomRight, float amount) {
    bool aboveTL = topLeft > amount;
    bool aboveTR = topRight > amount;
    bool aboveBL = bottomLeft > amount;
    bool aboveBR = bottomRight > amount;
    int count = int(aboveTL) + int(aboveTR) + int(aboveBL) + int(aboveBR);
    if (count == 0) {
        return 0.0;
    }
    if (count == 4) {
        return 1.0;
    }
    float top = thresholdEdgeAbove(topLeft, topRight, amount);
    float bottom = thresholdEdgeAbove(bottomLeft, bottomRight, amount);
    float left = thresholdEdgeAbove(topLeft, bottomLeft, amount);
    float right = thresholdEdgeAbove(topRight, bottomRight, amount);
    if (count == 1) {
        if (aboveTL) {
            return 0.5 * top * left;
        }
        if (aboveTR) {
            return 0.5 * top * right;
        }
        if (aboveBL) {
            return 0.5 * left * bottom;
        }
        return 0.5 * right * bottom;
    }
    if (count == 3) {
        if (!aboveTL) {
            return 1.0 - 0.5 * (1.0 - top) * (1.0 - left);
        }
        if (!aboveTR) {
            return 1.0 - 0.5 * (1.0 - top) * (1.0 - right);
        }
        if (!aboveBL) {
            return 1.0 - 0.5 * (1.0 - left) * (1.0 - bottom);
        }
        return 1.0 - 0.5 * (1.0 - right) * (1.0 - bottom);
    }
    if (aboveTL == aboveTR) {
        return 0.5 * (left + right);
    }
    if (aboveTL == aboveBL) {
        return 0.5 * (top + bottom);
    }
    return 0.5;
}

// Paints the premultiplied color, scaled by the pixel's coverage, where the input's alpha exceeds
// the threshold. The corner alphas are bilinear samples at the pixel's corners: the mean of the
// four texels around each corner, repeating the edge texels beyond the input.
fragment float4 alphaThresholdFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> input [[texture(0)]],
    sampler textureSampler [[sampler(0)]],
    constant AlphaThresholdUniforms &u [[buffer(0)]]
) {
    float2 frameSize = u.input.frameMax - u.input.frameMin;
    float2 local = (in.position.xy - u.input.frameMin) / frameSize;
    if (any(local < 0.0) || any(local >= 1.0)) {
        return float4(0.0);
    }
    float2 size = float2(input.get_width(), input.get_height());
    float2 pixel = floor(in.position.xy);
    float alpha[4];
    for (int corner = 0; corner < 4; ++corner) {
        float2 position = pixel + float2(corner & 1, corner >> 1);
        float2 cornerLocal = (position - u.input.frameMin) / frameSize;
        float2 uv = mix(u.input.atlasRect.xy, u.input.atlasRect.zw, clamp(cornerLocal, 0.0, 1.0));
        alpha[corner] = input.sample(textureSampler, clampUVToSampleRect(uv, u.input.sampleRect, size)).a;
    }
    float coverage = thresholdCoverage(alpha[0], alpha[1], alpha[2], alpha[3], u.amount);
    return u.color * coverage;
}
