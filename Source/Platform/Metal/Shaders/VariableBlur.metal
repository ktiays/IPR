//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Variable blur: builds a 9-tap separable binomial [1, 2, 1] / 4 Gaussian mip pyramid in compute
// and composites each pixel by sampling its continuous mask-weighted level of detail.

#pragma METAL fp math_mode(safe)

#include <metal_stdlib>

#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;

namespace {

// 9-tap separable binomial kernel [1/4, 1/2, 1/4] (x) [1/4, 1/2, 1/4].
// Exact 1D input-level variance per octave = 0.25 (bilinear 2x2) + 2.0 (binomial) = 2.25.
static inline half4 combineBinomial3x3(half4 center, half4 cardinalSum, half4 diagonalSum) {
    return center * 0.25h + cardinalSum * 0.125h + diagonalSum * 0.0625h;
}

static inline float2 mirrorCoordinate(float2 coord, float2 clampMin, float2 clampMax) {
    coord = select(coord, 2.0f * clampMin - coord, coord < clampMin);
    coord = select(coord, 2.0f * clampMax - coord, coord > clampMax);
    return clamp(coord, clampMin, clampMax);
}

static inline half4 sampleMirroredTexel(
    texture2d<float, access::sample> input,
    sampler textureSampler,
    constant VariableBlurMirrorCopyUniforms &u,
    float2 chainIndex,
    float2 inputSize
) {
    const float2 pixel = mirrorCoordinate(chainIndex - u.origin, u.clampMin, u.clampMax);
    const float2 local = inputLocal(u.input, pixel + 0.5f);
    return half4(input.sample(textureSampler, inputUV(u.input, local, inputSize)));
}

static inline half4 sampleMirroredBox2x2(
    texture2d<float, access::sample> input,
    sampler textureSampler,
    constant VariableBlurMirrorCopyUniforms &u,
    float2 baseIndex,
    float2 inputSize,
    bool alignedOneToOne
) {
    const float2 originPixel = baseIndex - u.origin;
    if (alignedOneToOne && all(originPixel >= u.clampMin) && all(originPixel + 1.0f <= u.clampMax)) {
        const float2 local = inputLocal(u.input, originPixel + 1.0f);
        return half4(input.sample(textureSampler, inputUV(u.input, local, inputSize)));
    }
    const float2 corners[4] = {
        float2(0.0f, 0.0f),
        float2(1.0f, 0.0f),
        float2(0.0f, 1.0f),
        float2(1.0f, 1.0f),
    };
    half4 sum = half4(0.0h);
    for (int i = 0; i < 4; ++i) {
        sum += sampleMirroredTexel(input, textureSampler, u, baseIndex + corners[i], inputSize);
    }
    return sum * 0.25h;
}

static inline float evaluateMaskAlpha(
    texture2d<float, access::sample> maskTexture,
    sampler textureSampler,
    float2 pixel,
    float4 atlasRect,
    float4 sampleRect,
    float2 frameMin,
    float2 frameMax,
    bool enabled
) {
    if (!enabled) {
        return 1.0f;
    }
    if (any(frameMax <= frameMin)) {
        return 0.0f;
    }
    const float2 local = (pixel - frameMin) / (frameMax - frameMin);
    if (any(local < 0.0f) || any(local >= 1.0f)) {
        return 0.0f;
    }
    const float2 size = float2(maskTexture.get_width(), maskTexture.get_height());
    const float2 uv = mix(atlasRect.xy, atlasRect.zw, local);
    return saturate(maskTexture.sample(textureSampler, clampUVToSampleRect(uv, sampleRect, size), level(0.0f)).a);
}

// Inverse of sigma^2(L) = (3/4) * (4^L - 1) for iterated 9-tap binomial downsampling.
static inline float blurSigmaToLod(float sigma) {
    if (sigma <= 0.0f) {
        return 0.0f;
    }
    return 0.5f * log2(1.0f + (12.0f / 11.0f) * sigma * sigma);
}

static inline float4 applyVariableBlurFill(
    float4 baseBlur,
    float2 uv,
    float2 pixel,
    texture2d<float, access::sample> chain,
    texture2d<float, access::sample> fillMask,
    sampler chainSampler,
    constant VariableBlurUniforms &u
) {
    const float fillLod = blurSigmaToLod(u.fillRadius);
    const float4 fillSample = chain.sample(chainSampler, uv, level(fillLod));
    const float3 fillRGB = fillSample.rgb / max(fillSample.a, 1e-6f);
    const float3 baseRGB = baseBlur.rgb / max(baseBlur.a, 1e-6f);
    const float weight = evaluateMaskAlpha(
        fillMask,
        chainSampler,
        pixel,
        u.fillMaskAtlasRect,
        u.fillMaskSampleRect,
        u.fillMaskFrameMin,
        u.fillMaskFrameMax,
        u.hasFillMask != 0
    );
    const float darken = weight * u.darkenOpacity;
    const float lighten = weight * u.lightenOpacity;
    float3 blended =
        darken * min(baseRGB, fillRGB) + lighten * max(baseRGB, fillRGB) + (1.0f - darken - lighten) * baseRGB;
    blended = mix(blended, fillRGB, weight * u.normalOpacity);
    return float4(blended * baseBlur.a, baseBlur.a);
}

} // namespace

kernel void variableBlurCopyKernel(
    texture2d<float, access::sample> input [[texture(0)]],
    texture2d<half, access::write> level [[texture(1)]],
    sampler textureSampler [[sampler(0)]],
    constant VariableBlurCopyUniforms &u [[buffer(0)]],
    uint2 gid [[thread_position_in_grid]]
) {
    if (gid.x >= u.width || gid.y >= u.height) {
        return;
    }
    const float2 pixel = float2(gid) + 0.5f - u.origin;
    const float2 local = inputLocal(u.input, pixel);
    half4 value = half4(0.0h);
    if (all(local >= 0.0f) && all(local < 1.0f)) {
        const float2 inputSize = float2(input.get_width(), input.get_height());
        value = half4(input.sample(textureSampler, inputUV(u.input, local, inputSize)));
    }
    level.write(value, gid);
}

kernel void variableBlurMirrorCopyKernel(
    texture2d<float, access::sample> input [[texture(0)]],
    texture2d<half, access::write> level [[texture(1)]],
    sampler textureSampler [[sampler(0)]],
    constant VariableBlurMirrorCopyUniforms &u [[buffer(0)]],
    uint2 gid [[thread_position_in_grid]]
) {
    if (gid.x >= u.width || gid.y >= u.height) {
        return;
    }
    const float2 inputSize = float2(input.get_width(), input.get_height());
    if (u.skipsBaseLevel == 0) {
        level.write(sampleMirroredTexel(input, textureSampler, u, float2(gid), inputSize), gid);
        return;
    }
    const float2 frameExtent = u.input.frameMax - u.input.frameMin;
    const float2 texelExtent = (u.input.atlasRect.zw - u.input.atlasRect.xy) * inputSize;
    const float2 texelOrigin = u.input.atlasRect.xy * inputSize - u.input.frameMin - u.origin;
    const bool alignedOneToOne =
        all(abs(texelExtent - frameExtent) < 1e-3f) && all(abs(texelOrigin - round(texelOrigin)) < 1e-3f);

    const float2 center = 2.0f * float2(gid);
    const float2 cardinal[4] = {float2(-2.0f, 0.0f), float2(2.0f, 0.0f), float2(0.0f, -2.0f), float2(0.0f, 2.0f)};
    const float2 diagonal[4] = {float2(-2.0f, -2.0f), float2(-2.0f, 2.0f), float2(2.0f, -2.0f), float2(2.0f, 2.0f)};

    const half4 centerSample = sampleMirroredBox2x2(input, textureSampler, u, center, inputSize, alignedOneToOne);
    half4 cardinalSum = half4(0.0h);
    half4 diagonalSum = half4(0.0h);
    for (int i = 0; i < 4; ++i) {
        cardinalSum += sampleMirroredBox2x2(input, textureSampler, u, center + cardinal[i], inputSize, alignedOneToOne);
        diagonalSum += sampleMirroredBox2x2(input, textureSampler, u, center + diagonal[i], inputSize, alignedOneToOne);
    }
    level.write(combineBinomial3x3(centerSample, cardinalSum, diagonalSum), gid);
}

kernel void variableBlurDownsampleKernel(
    texture2d<half, access::sample> source [[texture(0)]],
    texture2d<half, access::write> level [[texture(1)]],
    sampler textureSampler [[sampler(0)]],
    constant VariableBlurDownsampleUniforms &u [[buffer(0)]],
    uint2 gid [[thread_position_in_grid]]
) {
    if (gid.x >= u.width || gid.y >= u.height) {
        return;
    }
    const float2 center = (float2(gid) + 0.5f) * u.texel;
    const float2 cardinal[4] = {
        float2(-u.texel.x, 0.0f),
        float2(u.texel.x, 0.0f),
        float2(0.0f, -u.texel.y),
        float2(0.0f, u.texel.y),
    };
    const float2 diagonal[4] = {
        float2(-u.texel.x, -u.texel.y),
        float2(-u.texel.x, u.texel.y),
        float2(u.texel.x, -u.texel.y),
        float2(u.texel.x, u.texel.y),
    };

    const half4 centerSample = source.sample(textureSampler, center);
    half4 cardinalSum = half4(0.0h);
    half4 diagonalSum = half4(0.0h);
    for (int i = 0; i < 4; ++i) {
        cardinalSum += source.sample(textureSampler, center + cardinal[i]);
        diagonalSum += source.sample(textureSampler, center + diagonal[i]);
    }
    level.write(combineBinomial3x3(centerSample, cardinalSum, diagonalSum), gid);
}

fragment float4 variableBlurFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> chain [[texture(0)]],
    texture2d<float, access::sample> mask [[texture(1)]],
    texture2d<float, access::sample> fillMask [[texture(2)]],
    sampler chainSampler [[sampler(0)]],
    constant VariableBlurUniforms &u [[buffer(0)]]
) {
    const float2 pixel = in.position.xy;
    if (any(pixel < u.inputFrameMin) || any(pixel >= u.inputFrameMax)) {
        return float4(0.0f);
    }
    const float maskWeight = evaluateMaskAlpha(
        mask,
        chainSampler,
        pixel,
        u.maskAtlasRect,
        u.maskSampleRect,
        u.maskFrameMin,
        u.maskFrameMax,
        u.hasMask != 0
    );
    const float sigma = u.maxBlur * maskWeight;
    const float lod = blurSigmaToLod(sigma);
    const float2 uv = (pixel + u.chainOrigin) / u.chainSize;

    float4 blurred = chain.sample(chainSampler, uv, level(lod));
    if (u.normalizesEdges != 0) {
        blurred = float4(blurred.rgb / max(0.001f, blurred.a), 1.0f);
    }
    if (u.drawsFill != 0) {
        blurred = applyVariableBlurFill(blurred, uv, pixel, chain, fillMask, chainSampler, u);
    }
    if (u.fade != 0) {
        blurred *= smoothstep(0.0f, 0.25f, sigma);
    }
    return blurred;
}
