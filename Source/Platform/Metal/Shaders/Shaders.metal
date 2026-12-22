//
//  Created by ktiays on 2025/10/29.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

// No floating-point reassociation or contraction: each composite variant must evaluate the
// general composite's operations in the same order to write the same bytes, and projection
// carries numerical SDG data in the codec's FP32 operation order.
#pragma METAL fp math_mode(safe)

#include <metal_stdlib>

#include "ShaderTypes.h"
#include "CompositeCoverage.h"
#include "SDFMath.h"
#include "RoundedClipCoverage.h"
#include "ColorOperation.h"

using namespace metal;
using namespace ipr::shader;

// Writes one value over a rectangle of a staging texture: a uniform fill's raster, or zero where no
// raster lies. Dispatched in 16 x 16 threadgroups over the
// rectangle.
kernel void atlasRegionFillKernel(texture2d<float, access::write> output [[texture(0)]],
                                  constant AtlasRegionFill &fill [[buffer(0)]],
                                  uint2 gid [[thread_position_in_grid]]) {
    if (gid.x < fill.width && gid.y < fill.height) {
        output.write(fill.color, gid + uint2(fill.originX, fill.originY));
    }
}

vertex VertexOut compositeVertex(
    VertexIn in [[stage_in]],
    constant InstanceData *instances [[buffer(1)]],
    uint instanceId [[instance_id]]
) {
    constant InstanceData &instance = instances[instanceId];
    VertexOut out;
    // A corner takes the piece's edge values themselves, not an interpolation between them, so
    // pieces of a split quad that meet compute the same coordinate for their shared edge.
    float2 t = select(instance.pieceRect.xy, instance.pieceRect.zw, in.position > 0.5f);
    out.position = float4(mix(instance.positionRect.xy, instance.positionRect.zw, t), 0.0, 1.0);
    out.atlasRect = instance.atlasRect;
    out.sampleRect = instance.sampleRect;
    out.pixelMap = instance.pixelMap;
    out.edgeCoverage = instance.edgeCoverage;
    out.tint = instance.tint;
    out.localSize = instance.localSize;
    out.opacity = instance.opacity;
    out.clipOffset = instance.clipOffset;
    out.clipCount = instance.clipCount;
    return out;
}

// ipr::rendering::CompositeVariant.
constant constexpr uint kCompositePlain = 0;
constant constexpr uint kCompositeEdgeAntialiased = 1;
constant constexpr uint kCompositeCircularClip = 2;
constant constexpr uint kCompositeContinuousClip = 3;
constant constexpr uint kCompositeGeneral = 4;

// The draw color, premultiplied: (tint × opacity, opacity). With a
// tint of one it is the opacity on every channel, so a plain opacity writes the bytes it always did.
static inline float4 drawColor(VertexOut in) {
    return float4(in.tint.rgb * in.opacity, in.opacity);
}

// The sample of one composite fragment: a solid fill's color, or the texture at the fragment's
// position in the whole quad, clamped to the sample rect's texel centres.
template <bool Solid>
static inline float4 compositeSample(VertexOut in, float2 t, texture2d<float> texture, sampler textureSampler) {
    if (Solid) {
        return in.atlasRect;
    }
    float2 textureSize = float2(texture.get_width(), texture.get_height());
    float2 uv = clampUVToSampleRect(mix(in.atlasRect.xy, in.atlasRect.zw, t), in.sampleRect, textureSize);
    return texture.sample(textureSampler, uv);
}

// The coverage of one composite fragment: its clips and antialiased edges, the terms each variant
// evaluates.
template <uint Variant>
static inline float compositeFragmentCoverage(VertexOut in, float2 t, constant RoundedClipData *clips) {
    float2 local = t * in.localSize;
    float coverage = 1.0f;
    if (Variant == kCompositeCircularClip) {
        coverage = roundedClipTerm<false>(local, clips[in.clipOffset]);
    } else if (Variant == kCompositeContinuousClip) {
        coverage = roundedClipTerm<true>(local, clips[in.clipOffset]);
    } else if (Variant == kCompositeGeneral) {
        float2 footprint = fwidth(local);
        coverage = roundedClipCoverage(local, clips + in.clipOffset, in.clipCount);
        if (any(in.edgeCoverage >= 0.0f)) {
            coverage *= edgeAntialiasingCoverage(local, in.localSize, in.edgeCoverage, footprint);
        }
    } else if (Variant == kCompositeEdgeAntialiased) {
        coverage = edgeAntialiasingCoverage(local, in.localSize, in.edgeCoverage, fwidth(local));
    }
    return coverage;
}

// One composite fragment. The position in the whole quad comes from the fragment's pixel center
// and the quad's flat pixel map rather than from interpolation over the triangle, so a piece of a
// split quad shades each pixel with the whole quad's values. `Plain` evaluates no coverage
// derivative; the other variants keep the `fwidth` their coverage needs and differ from
// `General` only by terms that are exactly 1 for the instances they are selected for.
template <uint Variant, bool Solid>
static inline float4 compositeColor(VertexOut in, texture2d<float> texture, sampler textureSampler,
    constant RoundedClipData *clips) {
    float2 t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    float4 color = compositeSample<Solid>(in, t, texture, textureSampler);
    if (Variant == kCompositePlain) {
        return color * drawColor(in);
    }
    return color * (drawColor(in) * compositeFragmentCoverage<Variant>(in, t, clips));
}

#define IPR_COMPOSITE_ENTRY(name, variant, solid) \
    fragment float4 name(VertexOut in [[stage_in]], texture2d<float> texture [[texture(0)]], \
        sampler textureSampler [[sampler(0)]], constant RoundedClipData *clips [[buffer(0)]]) { \
        return compositeColor<variant, solid>(in, texture, textureSampler, clips); \
    }

IPR_COMPOSITE_ENTRY(compositePlainFragment, kCompositePlain, false)
IPR_COMPOSITE_ENTRY(compositeEdgeFragment, kCompositeEdgeAntialiased, false)
IPR_COMPOSITE_ENTRY(compositeCircularClipFragment, kCompositeCircularClip, false)
IPR_COMPOSITE_ENTRY(compositeContinuousClipFragment, kCompositeContinuousClip, false)
IPR_COMPOSITE_ENTRY(compositeFragment, kCompositeGeneral, false)
IPR_COMPOSITE_ENTRY(solidFillPlainFragment, kCompositePlain, true)
IPR_COMPOSITE_ENTRY(solidFillEdgeFragment, kCompositeEdgeAntialiased, true)
IPR_COMPOSITE_ENTRY(solidFillCircularClipFragment, kCompositeCircularClip, true)
IPR_COMPOSITE_ENTRY(solidFillContinuousClipFragment, kCompositeContinuousClip, true)
IPR_COMPOSITE_ENTRY(solidFillFragment, kCompositeGeneral, true)

#undef IPR_COMPOSITE_ENTRY

// An entry whose layer's last filter node is a color matrix drawn into the destination: the sample through the matrix's operation, in the precision `T`,
// times the draw color (one for kColorOperationMatrix3x3, kColorOperationMatrix3x3Bias,
// kColorOperationMatrix4x4Bias, and kColorOperationMatrix4x4BiasPremultiplied, whose matrix holds the layer's color),
// then times the entry's coverage.
template <typename T>
static inline float4 compositeColorMatrix(VertexOut in, texture2d<float> texture, sampler textureSampler,
    constant RoundedClipData *clips, constant ColorMatrixDrawUniforms &matrix) {
    float2 t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    const vec<T, 4> sample = vec<T, 4>(compositeSample<false>(in, t, texture, textureSampler));
    const vec<T, 4> result = colorOperation<T>(sample, matrix.columns, matrix.operation) * vec<T, 4>(drawColor(in));
    return float4(result) * compositeFragmentCoverage<kCompositeGeneral>(in, t, clips);
}

fragment float4 compositeColorMatrixFragment(VertexOut in [[stage_in]], texture2d<float> texture [[texture(0)]],
    sampler textureSampler [[sampler(0)]], constant RoundedClipData *clips [[buffer(0)]],
    constant ColorMatrixDrawUniforms &matrix [[buffer(1)]]) {
    return compositeColorMatrix<float>(in, texture, textureSampler, clips, matrix);
}

fragment float4 compositeColorMatrixHalfFragment(VertexOut in [[stage_in]], texture2d<float> texture [[texture(0)]],
    sampler textureSampler [[sampler(0)]], constant RoundedClipData *clips [[buffer(0)]],
    constant ColorMatrixDrawUniforms &matrix [[buffer(1)]]) {
    return compositeColorMatrix<half>(in, texture, textureSampler, clips, matrix);
}

fragment float4 compositeMaskedFragment(VertexOut in [[stage_in]], texture2d<float> texture [[texture(0)]],
    sampler textureSampler [[sampler(0)]], constant RoundedClipData *clips [[buffer(0)]],
    texture2d<float> mask [[texture(1)]], constant LayerMaskUniforms &maskUniforms [[buffer(1)]]) {
    const float2 t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    const float4 color = compositeSample<false>(in, t, texture, textureSampler);
    const float2 uv = mix(in.atlasRect.xy, in.atlasRect.zw, t) * maskUniforms.transform.xy + maskUniforms.transform.zw;
    const float2 maskSize = float2(mask.get_width(), mask.get_height());
    constexpr sampler maskSampler(filter::linear, address::clamp_to_edge);
    float alpha = mask.sample(maskSampler, clampUVToSampleRect(uv, maskUniforms.sampleRect, maskSize)).a;
    if (maskUniforms.inverts != 0) {
        alpha = 1.0f - alpha;
    }
    return color * (drawColor(in) * compositeFragmentCoverage<kCompositeGeneral>(in, t, clips)) * alpha;
}

fragment float4 compositeGradientFragment(VertexOut in [[stage_in]], texture2d<float> colorMap [[texture(0)]],
    texture2d<float> noise [[texture(1)]], constant RoundedClipData *clips [[buffer(0)]],
    constant GradientDrawUniforms &gradient [[buffer(1)]]) {
    constexpr uint kGradientRadial = 1u;
    constexpr uint kGradientConic = 2u;
    constexpr float kHalfPi = 1.57079632679f;
    constexpr float kInverseTwoPi = 0.15915494309f;
    const float2 t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    const float2 unit = mix(in.atlasRect.xy, in.atlasRect.zw, t);
    const float4 c = gradient.coordinates;
    float x;
    if (gradient.function == kGradientRadial) {
        const float2 point = mix(c.xy, c.zw, unit);
        x = sqrt(dot(point, point) + 1e-6f);
    } else if (gradient.function == kGradientConic) {
        const float a = mix(-1.0f, 1.0f, unit.x) - c.z;
        const float b = mix(1.0f, -1.0f, unit.y) + c.w;
        const float2 point = float2(c.x * a - c.y * b, c.y * a + c.x * b);
        const float angle = point.x == 0.0f ? copysign(kHalfPi, point.y) : atan2(point.y, point.x);
        x = 0.5f - angle * kInverseTwoPi;
    } else {
        x = dot(unit - c.xy, c.zw);
    }
    constexpr sampler clampedMap(filter::linear, address::clamp_to_edge);
    constexpr sampler repeatedMap(filter::linear, address::repeat);
    const float2 coordinate = float2(x, 0.5f);
    const float4 sample =
        gradient.function == kGradientConic ? colorMap.sample(repeatedMap, coordinate) : colorMap.sample(clampedMap, coordinate);
    float4 result = sample * (drawColor(in) * compositeFragmentCoverage<kCompositeGeneral>(in, t, clips));
    if (gradient.noiseScale != 0.0f) {
        constexpr sampler noiseSampler(address::repeat);
        const uint2 pixel = uint2(in.position.xy);
        const float4 n = (noise.sample(noiseSampler, float2(pixel) / 32.0f) - 0.5f) * gradient.noiseScale;
        const float3 rgb = n.rgb * result.a + result.rgb;
        const float alpha = saturate(((result.a > 0.0f && result.a < 1.0f) ? n.a : 0.0f) + result.a);
        const bool inSDR = all(result.rgb >= 0.0f) && all(result.rgb <= result.a);
        result = float4(inSDR ? clamp(rgb, 0.0f, alpha) : max(rgb, 0.0f), alpha);
    }
    return result;
}

// Shared pass-through vertex shader for full-screen filter passes.
vertex FullScreenVertexOut fullScreenVertex(
    const uint vertexID [[vertex_id]],
    const device FullScreenVertex *vertices [[buffer(0)]]
) {
    FullScreenVertexOut out;
    FullScreenVertex in = vertices[vertexID];
    out.position = float4(in.position, 0.0, 1.0);
    out.texCoord = in.texCoord;
    return out;
}

fragment float4 cornerMaskSaveFragment(FullScreenVertexOut in [[stage_in]],
    constant CornerMaskUniforms &u [[buffer(0)]], texture2d<float, access::read> destination [[texture(0)]]) {
    return destination.read(uint2(int2(in.position.xy) - u.savedOffset));
}

static inline bool projectSample(float2 p, constant ProjectionUniforms &u, thread float2 &uv) {
    float3 pixel = float3(p, 1.0);
    float w = dot(u.inverseW.xyz, pixel);
    float2 local = float2(dot(u.inverseX.xyz, pixel), dot(u.inverseY.xyz, pixel)) / w;
    uv = mix(u.atlasRect.xy, u.atlasRect.zw, (local - u.sourceFrame.xy) / (u.sourceFrame.zw - u.sourceFrame.xy));
    // Color sampling evaluates derivatives outside coverage too; never send a NaN UV to it.
    if (!all(isfinite(uv))) uv = u.atlasRect.xy;
    return w > 0.0 && w <= 1e6 && all(isfinite(local)) &&
        all(p < u.drawableSize) && all(p >= u.clipRect.xy) && all(p < u.clipRect.zw) &&
        all(local >= u.sourceFrame.xy) && all(local < u.sourceFrame.zw);
}

fragment float4 projectColorFragment(FullScreenVertexOut in [[stage_in]],
    constant ProjectionUniforms &u [[buffer(0)]], texture2d<float> source [[texture(0)]],
    sampler textureSampler [[sampler(0)]], constant RoundedClipData *clips [[buffer(1)]]) {
    float2 uv;
    bool valid = projectSample(in.position.xy, u, uv);
    // Evaluate derivatives before divergent coverage; UV derivatives preserve perspective LOD.
    float2 dx = dfdx(uv), dy = dfdy(uv);
    uv = clampUVToSampleRect(uv, u.sampleRect, float2(source.get_width(), source.get_height()));
    float4 value = source.sample(textureSampler, uv, gradient2d(dx, dy));
    float3 pixel = float3(in.position.xy, 1);
    float divisor = dot(u.inverseW.xyz, pixel);
    float2 local = float2(dot(u.inverseX.xyz, pixel), dot(u.inverseY.xyz, pixel)) / divisor - u.sourceFrame.xy;
    // Invalid projected neighbors must not inject NaNs into a valid pixel's derivatives.
    float2 extent = u.sourceFrame.zw - u.sourceFrame.xy;
    local = all(isfinite(local)) ? clamp(local, -extent, 2.0f * extent) : float2(0);
    float coverage = roundedClipCoverage(local, clips, u.roundedClipCount);
    return valid ? value * coverage : float4(0.0);
}
