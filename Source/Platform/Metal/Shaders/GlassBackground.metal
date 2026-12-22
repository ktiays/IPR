//
//  Created by ktiays on 2026/2/3.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ShaderTypes.h"
#include "SDFElement.h"
#include "GlassDraw.h"
#include "GaussianMath.h"

using namespace metal;
using namespace ipr::shader;

struct GlassBackgroundParams {
    float4 uvMatrix;
    float4 refraction;
    float4 outerAndBlur;
    float4 blurDistances;
    float4 blurWidths;
    float4 blurFill;
    float4 faceMatrix0;
    float4 faceMatrix1;
    float4 faceMatrix2;
    float4 faceAndClamp;
    float4 bleedMatrix0;
    float4 bleedMatrix1;
    float4 bleedMatrix2;
    float4 bleedParams;
    float4 bleedBand;
    float4 dispersion;
    float4 directions;
    float4 rimGeometry;
    float4 rimStyle;
    float4 ringGeometry;
    float4 ringStyle;
    float4 shadowGeometry;
    float4 shadowBackdrop;
    float4 shadowMatrix0;
    float4 shadowMatrix1;
    float4 shadowMatrix2;
    float4 shadowBlend;
    float4 toneHold;
    uint4 flags;
};

namespace {

constant uint kGlassFlagRefraction = 1u << 0;
constant uint kGlassFlagBlurFill = 1u << 1;
constant uint kGlassFlagBleed = 1u << 2;
constant uint kGlassFlagRimHighlight = 1u << 3;
constant uint kGlassFlagRingShadow = 1u << 4;
constant uint kGlassFlagDropShadow = 1u << 5;
constant uint kGlassFlagDispersion = 1u << 6;
constant uint kGlassFlagSkipsBaseLevel = 1u << 7;

constant float3 kRec709Luma = float3(0.2126f, 0.7152f, 0.0722f);
constant float kEps = 1e-6f;
constant float kWidthFloor = 1e-4f;

struct GlassSurface {
    float2 sourceUV;
    float2 shadowField;
    float2 ringField;
    float distance;
    float aaWidth;
    float2 normal;
    float coverage;
    float shapeWeight;
    float2 uvAxis;
    float4 sourceClamp;
    float edrScale;
};

static inline float2 projectNormalToUV(float2 normal, float4 uvMatrix) {
    return float2(dot(uvMatrix.xy, normal), dot(uvMatrix.zw, normal));
}

// Evaluates the dispersion axis in the shape's orthonormal (tangent, normal) frame:
// angle 0 is tangential (-normal.y, normal.x) and angle pi/2 is radial along the outward normal.
static inline float2 dispersionAxisUV(float2 normal, float2 dirCS, float4 uvMatrix) {
    const float2 tangent = float2(-normal.y, normal.x);
    return projectNormalToUV(tangent * dirCS.x + normal * dirCS.y, uvMatrix);
}

// Quarter-circle optical bevel profile:
//   p(u) = 1 - sqrt(1 - (1 - u)^2) = 1 - sqrt(u * (2 - u)), u = clamp((depth - offset) / height, 0, 1).
static inline float bevelDisplacement(float depth, float offset, float amount, float height) {
    if (amount == 0.0f) {
        return 0.0f;
    }
    const float effectiveDepth = depth - offset;
    if (height <= 0.0f) {
        return effectiveDepth <= 0.0f ? amount : 0.0f;
    }
    const float u = saturate(effectiveDepth / height);
    return amount * (1.0f - sqrt(max(0.0f, u * (2.0f - u))));
}

// Hermite smooth ramp supporting both ascending (edge0 < edge1) and descending (edge0 > edge1) bands.
static inline float hermiteRamp(float x, float edge0, float edge1) {
    const float span = edge1 - edge0;
    if (abs(span) < kEps) {
        return x >= edge0 ? 1.0f : 0.0f;
    }
    const float t = saturate((x - edge0) / span);
    return t * t * (3.0f - 2.0f * t);
}

// Exact inverse of the 9-tap separable binomial pyramid variance:
//   sigma^2(L) = (3/4) * (4^L - 1)  =>  L = 0.5 * log2(baseOffset + (4/3) * sigma^2).
// When the pyramid skips mip 0, baseOffset = 0.25 compensates the halving so the
// resolved mip level is continuous across skipped and unskipped chains.
static inline float blurSigmaToLod(float sigma, bool skipsBaseLevel) {
    if (sigma <= 0.0f) {
        return 0.0f;
    }
    const float baseOffset = skipsBaseLevel ? 0.25f : 1.0f;
    return 0.5f * log2(max(1.0f, baseOffset + (12.0f / 11.0f) * sigma * sigma));
}

static inline float evaluateLayeredBlurSigma(float d, float4 dists, float4 widths, float baseSigma) {
    float w = widths.x;
    if (d > dists.x) {
        if (d < dists.y) {
            const float span = dists.y - dists.x;
            w = span > kEps ? mix(widths.x, widths.y, (d - dists.x) / span) : widths.y;
        } else if (d < dists.z) {
            const float span = dists.z - dists.y;
            w = span > kEps ? mix(widths.y, widths.z, (d - dists.y) / span) : widths.z;
        } else if (d < dists.w) {
            const float span = dists.w - dists.z;
            w = span > kEps ? mix(widths.z, widths.w, (d - dists.z) / span) : widths.w;
        } else {
            w = widths.w;
        }
    }
    return baseSigma * w;
}

static inline float4 sampleBackdrop(
    texture2d<float, access::sample> source,
    sampler smp,
    float2 uv,
    float lod,
    float4 clampRect
) {
    return source.sample(smp, clamp(uv, clampRect.xy, clampRect.zw), metal::level(lod));
}

static inline float3 unpremultiplySafe(float4 color) {
    return color.rgb / max(color.a, kEps);
}

static inline float3 applyColorMatrix3x4(float3 rgb, float4 row0, float4 row1, float4 row2) {
    return float3(dot(rgb, row0.xyz), dot(rgb, row1.xyz), dot(rgb, row2.xyz)) + float3(row0.w, row1.w, row2.w);
}

// Reinhard rational luminance roll-off targeting ceiling `maxLuma` in (0, 1):
//   Y' = Y * maxLuma / (maxLuma + (1 - maxLuma) * Y), preserving channel chromaticity ratios.
static inline float3 applyLuminanceCeiling(float3 rgb, float maxLuma) {
    if (maxLuma >= 0.9999f) {
        return rgb;
    }
    const float luma = max(dot(rgb, kRec709Luma), 0.0f);
    const float scale = maxLuma / max(maxLuma + (1.0f - maxLuma) * luma, kEps);
    return rgb * scale;
}

static inline float3 applyFaceTransfer(float3 rgb, constant GlassBackgroundParams &p) {
    const float3 rolled = applyLuminanceCeiling(rgb, p.faceAndClamp.y);
    return applyColorMatrix3x4(rolled, p.faceMatrix0, p.faceMatrix1, p.faceMatrix2);
}

// 5-tap smooth RGB spectral integration across `[-offset, +offset]` around `center`.
static inline float4 sampleSpectralDispersion(
    texture2d<float, access::sample> source,
    sampler smp,
    float2 center,
    float2 offset,
    float lod,
    float4 clampRect
) {
    if (dot(offset, offset) < 1e-12f) {
        return sampleBackdrop(source, smp, center, lod, clampRect);
    }
    const float taps[5] = {-1.0f, -0.5f, 0.0f, 0.5f, 1.0f};
    const float3 weights[5] = {
        float3(0.00f, 0.00f, 0.65f),
        float3(0.00f, 0.25f, 0.35f),
        float3(0.00f, 0.50f, 0.00f),
        float3(0.35f, 0.25f, 0.00f),
        float3(0.65f, 0.00f, 0.00f),
    };
    float3 accumRGB = float3(0.0f);
    float accumAlpha = 0.0f;
    for (int i = 0; i < 5; ++i) {
        const float4 s = sampleBackdrop(source, smp, center + taps[i] * offset, lod, clampRect);
        accumRGB += unpremultiplySafe(s) * weights[i];
        accumAlpha += s.a;
    }
    const float meanAlpha = accumAlpha * 0.2f;
    return float4(accumRGB * meanAlpha, meanAlpha);
}

static inline float evaluateRimHighlight(GlassSurface surface, constant GlassBackgroundParams &p) {
    const float height = p.rimGeometry.x;
    const float amount = p.rimGeometry.w;
    if (height <= 0.0f || amount <= 0.0f || surface.shapeWeight <= 0.0f) {
        return 0.0f;
    }
    const float offset = p.rimGeometry.y;
    const float shifted = offset + surface.distance;
    const float depth = -shifted;
    const float halfWidth = surface.aaWidth * 0.5f;
    const bool exteriorStroke = (offset < 0.0f) && (abs(height + offset) < 1e-3f);
    if (shifted >= halfWidth || (exteriorStroke ? (surface.coverage >= 1.0f) : (depth >= height + halfWidth))) {
        return 0.0f;
    }
    const float invWidth = 1.0f / surface.aaWidth;
    const float outerEdge = saturate(depth * invWidth + 0.5f);
    float innerEdge = 1.0f - surface.coverage;
    float radial = 1.0f;
    if (!exteriorStroke) {
        innerEdge = saturate((height - depth) * invWidth + 0.5f);
        const float t = 1.0f - saturate(depth / height);
        radial = t * t * (3.0f - 2.0f * t);
    }
    const float envelope = radial * surface.shapeWeight * innerEdge * outerEdge;

    const float cosSpread = p.rimGeometry.z;
    const float alignment = abs(dot(p.directions.zw, surface.normal));
    const float lobe = saturate((alignment - cosSpread) / max(1.0f - cosSpread, kEps));
    const float angular = pow(lobe, 1.0f + amount);
    return envelope * angular;
}

static inline float evaluateRingShadow(GlassSurface surface, constant GlassBackgroundParams &p) {
    const float opacity = p.ringStyle.x;
    const float interiorMask = p.ringStyle.y;
    if (opacity <= 0.0f || (surface.coverage <= 0.0f && interiorMask >= 1.0f)) {
        return 0.0f;
    }
    const float invRadius = 1.0f / max(p.ringGeometry.w, kEps);
    const float r0 = surface.ringField.x * invRadius;
    const float r1 = r0 + p.ringGeometry.z * invRadius;
    const float band = saturate(
        gaussianShadowFalloff(r0 * kInverseSqrt2) - gaussianShadowFalloff(r1 * kInverseSqrt2)
    );
    return opacity * surface.ringField.y * band * mix(1.0f, surface.coverage, interiorMask);
}

static inline float4 evaluateDropShadow(
    GlassSurface surface,
    texture2d<float, access::sample> source,
    sampler smp,
    constant GlassBackgroundParams &p,
    bool skipsBaseLevel,
    thread float &shadowCoverageOut
) {
    shadowCoverageOut = 0.0f;
    if (surface.coverage >= 1.0f || p.shadowGeometry.w <= 0.0f) {
        return float4(0.0f);
    }
    const float invRadius = 1.0f / max(p.shadowGeometry.z, kEps);
    const float falloff = gaussianShadowFalloff(surface.shadowField.x * invRadius);
    shadowCoverageOut = falloff * surface.shadowField.y * p.shadowGeometry.w;

    const float contribution = p.shadowBlend.x;
    const float fillAlpha = p.shadowBlend.y;
    float4 shadowTint;
    if (contribution > kEps) {
        const float shift = bevelDisplacement(
            -surface.distance, p.shadowBackdrop.z, p.shadowBackdrop.x, p.shadowBackdrop.y
        );
        const float2 readUV = surface.sourceUV + shift * surface.uvAxis;
        const float lod = blurSigmaToLod(p.shadowBackdrop.w, skipsBaseLevel);
        const float3 straight = unpremultiplySafe(sampleBackdrop(source, smp, readUV, lod, surface.sourceClamp));
        const float3 matrixRGB = float3(
            dot(straight, p.shadowMatrix0.xyz),
            dot(straight, p.shadowMatrix1.xyz),
            dot(straight, p.shadowMatrix2.xyz)
        ) * contribution + float3(p.shadowMatrix0.w, p.shadowMatrix1.w, p.shadowMatrix2.w);
        shadowTint = float4(matrixRGB, mix(fillAlpha, 1.0f, contribution));
    } else {
        shadowTint = float4(p.shadowMatrix0.w, p.shadowMatrix1.w, p.shadowMatrix2.w, fillAlpha);
    }
    return shadowTint * shadowCoverageOut;
}

static inline float4 evaluateFaceLayer(
    GlassSurface surface,
    texture2d<float, access::sample> source,
    sampler smp,
    constant GlassBackgroundParams &p
) {
    if (surface.coverage <= 0.0f) {
        return float4(0.0f);
    }
    const uint flags = p.flags.x;
    const bool hasRefraction = (flags & kGlassFlagRefraction) != 0u;
    const bool hasBlurFill = (flags & kGlassFlagBlurFill) != 0u;
    const bool hasBleed = (flags & kGlassFlagBleed) != 0u;
    const bool hasDispersion = (flags & kGlassFlagDispersion) != 0u;
    const bool skipsBaseLevel = (flags & kGlassFlagSkipsBaseLevel) != 0u;

    const float depth = -surface.distance;
    const float baseSigma = p.outerAndBlur.w;
    float4 primarySample;

    if (hasRefraction || hasDispersion) {
        const float innerShift = bevelDisplacement(depth, 0.0f, p.refraction.x, p.refraction.y);
        const float sigma = evaluateLayeredBlurSigma(surface.distance + innerShift, p.blurDistances, p.blurWidths, baseSigma);
        const float lod = blurSigmaToLod(sigma, skipsBaseLevel);
        const float2 refractedUV = surface.sourceUV + innerShift * surface.uvAxis;
        if (hasDispersion) {
            const float amp = bevelDisplacement(depth, p.dispersion.z, p.dispersion.x, p.dispersion.y);
            const float2 dispDir = dispersionAxisUV(surface.normal, p.directions.xy, p.uvMatrix);
            primarySample = sampleSpectralDispersion(source, smp, refractedUV, amp * dispDir, lod, surface.sourceClamp);
        } else {
            primarySample = sampleBackdrop(source, smp, refractedUV, lod, surface.sourceClamp);
        }
    } else {
        const float lod = blurSigmaToLod(baseSigma * p.blurWidths.x, skipsBaseLevel);
        primarySample = sampleBackdrop(source, smp, surface.sourceUV, lod, surface.sourceClamp);
    }

    float4 face = float4(unpremultiplySafe(primarySample), 1.0f);

    if (hasBlurFill) {
        const float fillLod = blurSigmaToLod(p.blurFill.x, skipsBaseLevel);
        const float3 fillRGB = unpremultiplySafe(sampleBackdrop(source, smp, surface.sourceUV, fillLod, surface.sourceClamp));
        const float darken = p.blurFill.y;
        const float lighten = p.blurFill.z;
        const float3 blended =
            lighten * max(face.rgb, fillRGB) + darken * min(face.rgb, fillRGB) + (1.0f - darken - lighten) * face.rgb;
        face = float4(mix(blended, fillRGB, p.blurFill.w), 1.0f);
    }

    if (hasRefraction && p.outerAndBlur.z > 0.0f) {
        const float mixFactor = hermiteRamp(surface.distance, p.outerAndBlur.x, p.outerAndBlur.y);
        if (mixFactor > 0.0f) {
            const float outerShift = bevelDisplacement(depth, 0.0f, p.refraction.z, p.refraction.w);
            const float outerSigma =
                evaluateLayeredBlurSigma(surface.distance + outerShift, p.blurDistances, p.blurWidths, baseSigma);
            const float2 outerUV = surface.sourceUV + outerShift * surface.uvAxis;
            const float4 outerSample =
                sampleBackdrop(source, smp, outerUV, blurSigmaToLod(outerSigma, skipsBaseLevel), surface.sourceClamp);
            face = mix(face, float4(unpremultiplySafe(outerSample), outerSample.a), p.outerAndBlur.z * mixFactor);
        }
    }

    const float faceOpacity = p.faceAndClamp.x;
    if (faceOpacity > 0.0f) {
        face = float4(mix(face.rgb, applyFaceTransfer(face.rgb, p), faceOpacity), face.a);
    }

    if (hasBleed) {
        const float band = hermiteRamp(surface.distance, p.bleedBand.x, p.bleedBand.y);
        if (band > 0.0f) {
            const float bleedShift = bevelDisplacement(depth, 0.0f, p.bleedParams.x, p.bleedParams.y);
            const float2 bleedUV = surface.sourceUV + bleedShift * surface.uvAxis;
            const float bleedLod = blurSigmaToLod(p.bleedParams.z, skipsBaseLevel);
            const float3 bleedSrc = unpremultiplySafe(sampleBackdrop(source, smp, bleedUV, bleedLod, surface.sourceClamp));
            const float3 bleedRGB = applyColorMatrix3x4(bleedSrc, p.bleedMatrix0, p.bleedMatrix1, p.bleedMatrix2);
            const float luma = saturate(dot(face.rgb, kRec709Luma));
            const float tone = p.bleedBand.z > 0.5f ? luma : (1.0f - luma);
            const float weight = band * (tone * tone * tone) * p.bleedParams.w;
            face = float4(mix(face.rgb, bleedRGB, weight), face.a);
        }
    }

    return face;
}

// Beer-Lambert exponential rim lighting: preserves chromatic ratios under negative bias
// (absorption) and smoothly lifts midtones toward white under positive bias (catchlight).
static inline float4 applyRimLighting(
    float4 composited,
    float highlight,
    GlassSurface surface,
    texture2d<float, access::sample> source,
    sampler smp,
    constant GlassBackgroundParams &p
) {
    float3 rgb = composited.rgb;
    float3 backdrop = float3(0.0f);
    if (composited.a < 1.0f) {
        backdrop = unpremultiplySafe(sampleBackdrop(source, smp, surface.sourceUV, 0.0f, surface.sourceClamp));
        float3 exterior = backdrop;
        const float faceOpacity = p.faceAndClamp.x;
        if (faceOpacity > 0.0f) {
            const float3 transferred = applyFaceTransfer(backdrop, p);
            exterior = mix(backdrop, transferred, faceOpacity * highlight);
        }
        rgb = exterior * (1.0f - composited.a) + composited.rgb;
    }
    const float bias = p.rimStyle.x * highlight;
    float3 lit;
    if (bias < 0.0f) {
        lit = rgb * exp(2.0f * bias);
    } else {
        lit = 1.0f - (1.0f - rgb) * exp(-2.0f * bias);
    }
    const float extension = p.rimStyle.y * highlight;
    const float litAlpha = composited.a + (1.0f - composited.a) * extension;
    return float4(lit - (1.0f - litAlpha) * backdrop, litAlpha);
}

static inline float4 applyToneHoldAndClamp(float4 color, float distance, float edrScale, constant GlassBackgroundParams &p) {
    if (p.toneHold.x > 0.0f) {
        const float holdRamp = 1.0f - hermiteRamp(distance, p.toneHold.y, p.toneHold.z);
        const float clampedAlpha = saturate(color.a);
        const float4 held = float4(p.toneHold.w * unpremultiplySafe(color) * clampedAlpha, clampedAlpha);
        color = mix(color, held, holdRamp * p.toneHold.x);
    }
    const float clampLimit = p.faceAndClamp.z;
    if (clampLimit > 0.0f) {
        float3 straight = unpremultiplySafe(color);
        if (p.faceAndClamp.w > 0.5f) {
            const float peak = max(max(straight.x, straight.y), straight.z);
            if (peak > clampLimit) {
                straight *= clampLimit / peak;
            }
        } else {
            straight = clamp(straight, float3(0.0f), float3(clampLimit));
        }
        color = float4(straight * color.a, color.a);
    }
    return float4(edrScale * color.rgb, color.a);
}

static inline float4 shadeGlassBackground(
    GlassSurface surface,
    texture2d<float, access::sample> source,
    sampler smp,
    constant GlassBackgroundParams &p
) {
    const uint flags = p.flags.x;
    const bool hasRim = (flags & kGlassFlagRimHighlight) != 0u;
    const bool hasRing = (flags & kGlassFlagRingShadow) != 0u;
    const bool hasShadow = (flags & kGlassFlagDropShadow) != 0u;
    const bool skipsBaseLevel = (flags & kGlassFlagSkipsBaseLevel) != 0u;

    const float highlight = hasRim ? evaluateRimHighlight(surface, p) : 0.0f;
    const float ring = hasRing ? evaluateRingShadow(surface, p) : 0.0f;

    float shadowCoverage = 0.0f;
    const float4 shadow = hasShadow ? evaluateDropShadow(surface, source, smp, p, skipsBaseLevel, shadowCoverage) : float4(0.0f);
    if (surface.coverage <= 0.0f && shadowCoverage < kEps && highlight < kEps && ring < kEps) {
        discard_fragment();
    }

    const float4 face = evaluateFaceLayer(surface, source, smp, p);
    float4 composited = mix(shadow, face, surface.coverage);
    if (hasRing && ring > 0.0f) {
        composited = composited * (1.0f - ring) + float4(0.0f, 0.0f, 0.0f, ring);
    }
    if (hasRim && highlight > kEps) {
        composited = applyRimLighting(composited, highlight, surface, source, smp, p);
    }
    return applyToneHoldAndClamp(composited, surface.distance, surface.edrScale, p);
}

} // namespace

fragment float4 glassBackgroundTextureFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> source [[texture(0)]],
    texture2d<float, access::sample> shape [[texture(1)]],
    sampler sourceSampler [[sampler(0)]],
    sampler shapeSampler [[sampler(1)]],
    constant GlassBackgroundParams &p [[buffer(0)]],
    constant GlassDrawUniforms &draw [[buffer(1)]]
) {
    const float2 position = in.position.xy;
    if (!glassInsideQuad(position, draw)) {
        discard_fragment();
    }
    const float2 shapeUV = position * draw.shapeMap.xy + draw.shapeMap.zw;
    const float4 field = shape.sample(shapeSampler, clamp(shapeUV, draw.shapeClamp.xy, draw.shapeClamp.zw));
    const float d = field.x;
    const float fw = max(fwidth(d), kWidthFloor);
    const float cov = field.w * saturate(-d / fw + 0.5f);

    float2 shadowField = float2(0.0f);
    if ((p.flags.x & kGlassFlagDropShadow) != 0u && cov < 1.0f) {
        shadowField = shape.sample(shapeSampler, clamp(shapeUV + p.shadowGeometry.xy, draw.shapeClamp.xy, draw.shapeClamp.zw)).xw;
    }
    float2 ringField = float2(0.0f);
    if ((p.flags.x & kGlassFlagRingShadow) != 0u && (cov > 0.0f || p.ringStyle.y < 1.0f)) {
        ringField = shape.sample(shapeSampler, clamp(shapeUV + p.ringGeometry.xy, draw.shapeClamp.xy, draw.shapeClamp.zw)).xw;
    }

    const float2 normal = field.yz;
    const GlassSurface surface{
        glassSourcePoint(position, draw),
        shadowField,
        ringField,
        d,
        fw,
        normal,
        cov,
        field.w,
        projectNormalToUV(normal, p.uvMatrix),
        draw.sourceClamp,
        draw.edrScale,
    };
    return shadeGlassBackground(surface, source, sourceSampler, p);
}

fragment float4 glassBackgroundSDFFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> source [[texture(0)]],
    sampler sourceSampler [[sampler(0)]],
    constant GlassBackgroundParams &p [[buffer(0)]],
    constant GlassDrawUniforms &draw [[buffer(1)]]
) {
    const float2 position = in.position.xy;
    const float2 sdfPoint = glassSDFPoint(position, draw);
    const GlassPartRegion part = glassPartRegion(sdfPoint, draw);
    const float4 element = glassElement<float>(sdfPoint, part.useBox, part.perCorner, draw.field);
    const float rawWidth = max(fwidth(element.x), kWidthFloor);

    const bool insideElement = part.insideElement;
    const float d = insideElement ? element.x : 0.0f;
    const float2 normal = insideElement ? element.yz : float2(0.0f);
    const float fw = insideElement ? rawWidth : kWidthFloor;
    const float cov = insideElement ? element.w * saturate(-d / fw + 0.5f) : 0.0f;

    float2 shadowField = float2(0.0f);
    if ((p.flags.x & kGlassFlagDropShadow) != 0u && cov < 1.0f) {
        shadowField = glassElement<float>(sdfPoint + p.shadowGeometry.xy, false, part.perCorner, draw.field).xw;
    }
    float2 ringField = float2(0.0f);
    if ((p.flags.x & kGlassFlagRingShadow) != 0u && (cov > 0.0f || p.ringStyle.y < 1.0f)) {
        ringField = glassElement<float>(sdfPoint + p.ringGeometry.xy, false, part.perCorner, draw.field).xw;
    }

    const GlassSurface surface{
        glassSourcePoint(position, draw),
        shadowField,
        ringField,
        d,
        fw,
        normal,
        cov,
        insideElement ? 1.0f : 0.0f,
        projectNormalToUV(normal, p.uvMatrix),
        draw.sourceClamp,
        draw.edrScale,
    };
    return shadeGlassBackground(surface, source, sourceSampler, p);
}
