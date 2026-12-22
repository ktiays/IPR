//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

layout(constant_id = 0) const uint kFragment = 0u;

const uint kBlurSample = 0u;
const uint kBlurClear = 1u;
const uint kBlurSinglePass = 2u;
const uint kBlurDownsample4 = 3u;
const uint kBlurDownsample8 = 4u;
const uint kBlurSeparable = 5u;
const uint kBlurUnpremultiply = 6u;
const uint kBlurColorAlpha = 7u;
const uint kBlurKeptSourceMask = 8u;

layout(set = 0, binding = 0) uniform sampler2D texture0;
layout(set = 0, binding = 1) uniform sampler2D texture1;

layout(std430, set = 0, binding = 4) readonly buffer FragmentUniformBuffer {
    vec2 offset[8];
    vec4 weight[2];
    vec4 color;
    float divide;
    float edrScale;
    int pairCount;
    int hasCenter;
} u;

layout(location = 0) in vec2 inTexcoord0;
layout(location = 1) in vec2 inTexcoord1;
layout(location = 0) out vec4 outColor;

vec4 blurSample(vec2 texcoord) {
    return textureLod(texture0, texcoord, 0.0);
}

vec4 blurSampleClamped(vec2 texcoord, vec2 minUV) {
    vec4 color = textureLod(texture0, max(texcoord, minUV), 0.0);
    if ((u.hasCenter & 2) != 0) {
        vec2 size = vec2(textureSize(texture0, 0));
        vec2 p = texcoord * size;
        vec2 fade = clamp(p + 0.5, vec2(0.0), vec2(1.0)) * clamp(size + 0.5 - p, vec2(0.0), vec2(1.0));
        color *= fade.x * fade.y;
    }
    return color;
}

float kernelWeight(int index) {
    return u.weight[index / 4][index % 4];
}

vec4 finishBlurColor(vec4 accum, bool allowsNormalization) {
    if (allowsNormalization && u.divide != 0.0) {
        accum /= max(0.001, accum.a);
    }
    return vec4(accum.rgb * u.edrScale, accum.a);
}

vec4 evaluateSeparableGaussian(vec2 center, vec2 minUV, int pairCount, bool includeCenter) {
    vec4 accum = vec4(0.0);
    int weightIndex = 0;
    if (includeCenter) {
        accum = blurSampleClamped(center, minUV) * kernelWeight(0);
        weightIndex = 1;
    }
    for (int pair = 0; pair < pairCount; ++pair) {
        vec2 delta = u.offset[pair];
        vec4 symmetricSum = blurSampleClamped(center - delta, minUV) + blurSampleClamped(center + delta, minUV);
        accum = fma(vec4(kernelWeight(weightIndex + pair)), symmetricSum, accum);
    }
    return accum;
}

vec4 evaluateBox4(vec2 center, vec2 minUV) {
    vec4 sum = vec4(0.0);
    for (int index = 0; index < 4; ++index) {
        sum += blurSampleClamped(center + u.offset[index], minUV);
    }
    return finishBlurColor(sum * u.weight[0].x, true);
}

vec4 evaluateWeighted4(vec2 center, vec2 minUV) {
    vec4 accum = vec4(0.0);
    for (int index = 0; index < 4; ++index) {
        accum = fma(blurSampleClamped(center + u.offset[index], minUV), vec4(kernelWeight(index)), accum);
    }
    return finishBlurColor(accum, false);
}

vec4 evaluateGrid16(vec2 center, vec2 minUV) {
    const vec2 quadrantSigns[4] = vec2[4](
        vec2(1.0, 1.0),
        vec2(1.0, -1.0),
        vec2(-1.0, 1.0),
        vec2(-1.0, -1.0)
    );
    vec4 accum = vec4(0.0);
    for (int quadrant = 0; quadrant < 4; ++quadrant) {
        for (int index = 0; index < 4; ++index) {
            vec2 delta = quadrantSigns[quadrant] * u.offset[index];
            accum = fma(blurSampleClamped(center + delta, minUV), vec4(0.0625), accum);
        }
    }
    return finishBlurColor(accum, false);
}

void main() {
    switch (kFragment) {
        case kBlurSample: {
            outColor = blurSampleClamped(inTexcoord0, inTexcoord1);
            return;
        }
        case kBlurClear: {
            outColor = vec4(0.0);
            return;
        }
        case kBlurSinglePass: {
            outColor = evaluateBox4(inTexcoord0, inTexcoord1);
            return;
        }
        case kBlurDownsample4: {
            outColor = evaluateWeighted4(inTexcoord0, inTexcoord1);
            return;
        }
        case kBlurDownsample8: {
            outColor = evaluateGrid16(inTexcoord0, inTexcoord1);
            return;
        }
        case kBlurSeparable: {
            int pairs = clamp(u.pairCount, 0, 7);
            bool includeCenter = (u.hasCenter & 1) != 0;
            outColor = finishBlurColor(
                evaluateSeparableGaussian(inTexcoord0, inTexcoord1, pairs, includeCenter),
                !includeCenter
            );
            return;
        }
        case kBlurUnpremultiply: {
            vec4 sampleColor = blurSample(inTexcoord0);
            outColor = vec4(sampleColor.rgb / max(sampleColor.a, 1e-6), 1.0);
            return;
        }
        case kBlurColorAlpha: {
            outColor = u.color * blurSample(inTexcoord0).a;
            return;
        }
        case kBlurKeptSourceMask: {
            float kept = textureLod(texture1, inTexcoord1, 0.0).a;
            outColor = u.color * blurSample(inTexcoord0).a * (1.0 - kept);
            return;
        }
        default: {
            vec4 sampleColor = blurSample(inTexcoord0);
            if (sampleColor.a < 0.5) {
                discard;
            }
            vec2 normal = normalize(vec2(sampleColor.g, sampleColor.b));
            outColor = vec4(sampleColor.r / sampleColor.a, normal.x, normal.y, 1.0);
            return;
        }
    }
}
