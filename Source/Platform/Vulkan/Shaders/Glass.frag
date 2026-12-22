//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450
#extension GL_GOOGLE_include_directive : require

#ifndef IPR_GLASS_KIND
#define IPR_GLASS_KIND 0
#endif

#include "Common.glsl"
#include "Sampling.glsl"
#include "SDFElement.glsl"

layout(set = 0, binding = 0) uniform sampler2D source;
layout(set = 0, binding = 1) uniform sampler2D shape;

#if IPR_GLASS_KIND == 0 || IPR_GLASS_KIND == 1

layout(std430, set = 0, binding = 2) readonly buffer GlassBackgroundBuffer {
    vec4 uvMatrix;
    vec4 refraction;
    vec4 outerAndBlur;
    vec4 blurDistances;
    vec4 blurWidths;
    vec4 blurFill;
    vec4 faceMatrix0;
    vec4 faceMatrix1;
    vec4 faceMatrix2;
    vec4 faceAndClamp;
    vec4 bleedMatrix0;
    vec4 bleedMatrix1;
    vec4 bleedMatrix2;
    vec4 bleedParams;
    vec4 bleedBand;
    vec4 dispersion;
    vec4 directions;
    vec4 rimGeometry;
    vec4 rimStyle;
    vec4 ringGeometry;
    vec4 ringStyle;
    vec4 shadowGeometry;
    vec4 shadowBackdrop;
    vec4 shadowMatrix0;
    vec4 shadowMatrix1;
    vec4 shadowMatrix2;
    vec4 shadowBlend;
    vec4 toneHold;
    uvec4 flags;
} params;

layout(std430, set = 0, binding = 3) readonly buffer GlassDrawBuffer {
    SDFFieldInput field;
    vec4 sourceMap;
    vec4 sourceTextureMap;
    vec4 sourceClamp;
    vec4 shapeMap;
    vec4 shapeClamp;
    vec4 quad;
    vec2 partHalfExtent;
    vec2 partInner;
    vec4 outerRect;
    int perCorner;
    int nineParts;
    int drawsCenter;
    int outerParts;
    float edrScale;
    int pad0;
    int pad1;
    int pad2;
} glassDraw;

#else

layout(std430, set = 0, binding = 2) readonly buffer GlassDrawBuffer {
    SDFFieldInput field;
    vec4 sourceMap;
    vec4 sourceTextureMap;
    vec4 sourceClamp;
    vec4 shapeMap;
    vec4 shapeClamp;
    vec4 quad;
    vec2 partHalfExtent;
    vec2 partInner;
    vec4 outerRect;
    int perCorner;
    int nineParts;
    int drawsCenter;
    int outerParts;
    float edrScale;
    int pad0;
    int pad1;
    int pad2;
} glassDraw;

layout(std430, set = 0, binding = 3) readonly buffer GlassForegroundBuffer {
    vec4 uvMatrix;
    vec4 refraction;
    vec4 dispersion;
    vec4 directions;
    vec4 edgeFade;
} fgParams;

#endif

layout(location = 0) out vec4 outColor;

const float kEps = 1e-6;
const float kWidthFloor = 1e-4;

vec2 rotate2D(vec2 v, vec2 cs) {
    return vec2(cs.x * v.x - cs.y * v.y, cs.y * v.x + cs.x * v.y);
}

vec2 projectNormalToUV(vec2 normal, vec4 uvMatrix) {
    return vec2(dot(uvMatrix.xy, normal), dot(uvMatrix.zw, normal));
}

vec2 dispersionAxisUV(vec2 normal, vec2 dirCS, vec4 uvMatrix) {
    vec2 tangent = vec2(-normal.y, normal.x);
    return projectNormalToUV(tangent * dirCS.x + normal * dirCS.y, uvMatrix);
}

float bevelDisplacement(float depth, float offset, float amount, float height) {
    if (amount == 0.0) {
        return 0.0;
    }
    float effectiveDepth = depth - offset;
    if (height <= 0.0) {
        return effectiveDepth <= 0.0 ? amount : 0.0;
    }
    float u = saturate(effectiveDepth / height);
    return amount * (1.0 - sqrt(max(0.0, u * (2.0 - u))));
}

vec4 glassElement(vec2 p, bool useBox, bool perCorner) {
    SDFFieldInput field = glassDraw.field;
    return sdfElementTexel(
        p,
        field.halfSize,
        field.radii,
        field.blend,
        perCorner && !useBox,
        field.ovalization,
        field.gradientMatrix,
        useBox
    );
}

struct GlassPartRegion {
    bool visible;
    bool insideElement;
    bool useBox;
    bool perCorner;
};

GlassPartRegion glassPartRegion(vec2 p) {
    vec2 a = abs(p);
    bool perCorner = glassDraw.perCorner != 0;
    if (any(greaterThan(a, glassDraw.partHalfExtent))) {
        bool inOuter = glassDraw.outerParts != 0 &&
            all(greaterThanEqual(p, glassDraw.outerRect.xy)) &&
            all(lessThanEqual(p, glassDraw.outerRect.zw));
        return GlassPartRegion(inOuter, false, false, perCorner);
    }
    if (glassDraw.nineParts == 0) {
        return GlassPartRegion(true, true, false, perCorner);
    }
    bool cornerX = a.x >= glassDraw.partInner.x;
    bool cornerY = a.y >= glassDraw.partInner.y;
    if (cornerX && cornerY) {
        return GlassPartRegion(true, true, false, perCorner);
    }
    if (!cornerX && !cornerY && glassDraw.drawsCenter == 0) {
        return GlassPartRegion(false, true, true, perCorner);
    }
    return GlassPartRegion(true, true, true, perCorner);
}

vec2 glassSourcePoint(vec2 position) {
    return position * glassDraw.sourceMap.xy + glassDraw.sourceMap.zw;
}

bool glassInsideQuad(vec2 position) {
    return all(greaterThanEqual(position, glassDraw.quad.xy)) && all(lessThan(position, glassDraw.quad.zw));
}

vec2 glassSDFPoint(vec2 position) {
    SDFFieldInput field = glassDraw.field;
    return vec2(dot(field.elementMatrix.xz, position), dot(field.elementMatrix.yw, position)) + field.elementOffset;
}

#if IPR_GLASS_KIND == 0 || IPR_GLASS_KIND == 1

const uint kGlassFlagRefraction = 1u << 0;
const uint kGlassFlagBlurFill = 1u << 1;
const uint kGlassFlagBleed = 1u << 2;
const uint kGlassFlagRimHighlight = 1u << 3;
const uint kGlassFlagRingShadow = 1u << 4;
const uint kGlassFlagDropShadow = 1u << 5;
const uint kGlassFlagDispersion = 1u << 6;
const uint kGlassFlagSkipsBaseLevel = 1u << 7;
const vec3 kRec709Luma = vec3(0.2126, 0.7152, 0.0722);

struct GlassSurface {
    vec2 sourceUV;
    vec2 shadowField;
    vec2 ringField;
    float distance;
    float aaWidth;
    vec2 normal;
    float coverage;
    float shapeWeight;
    vec2 uvAxis;
    vec4 sourceClamp;
    float edrScale;
};

float hermiteRamp(float x, float edge0, float edge1) {
    float span = edge1 - edge0;
    if (abs(span) < kEps) {
        return x >= edge0 ? 1.0 : 0.0;
    }
    float t = saturate((x - edge0) / span);
    return t * t * (3.0 - 2.0 * t);
}

float blurSigmaToLod(float sigma, bool skipsBaseLevel) {
    if (sigma <= 0.0) {
        return 0.0;
    }
    float baseOffset = skipsBaseLevel ? 0.25 : 1.0;
    return 0.5 * log2(max(1.0, baseOffset + (12.0 / 11.0) * sigma * sigma));
}

float evaluateLayeredBlurSigma(float d, vec4 dists, vec4 widths, float baseSigma) {
    float w = widths.x;
    if (d > dists.x) {
        if (d < dists.y) {
            float span = dists.y - dists.x;
            w = span > kEps ? mix(widths.x, widths.y, (d - dists.x) / span) : widths.y;
        } else if (d < dists.z) {
            float span = dists.z - dists.y;
            w = span > kEps ? mix(widths.y, widths.z, (d - dists.y) / span) : widths.z;
        } else if (d < dists.w) {
            float span = dists.w - dists.z;
            w = span > kEps ? mix(widths.z, widths.w, (d - dists.z) / span) : widths.w;
        } else {
            w = widths.w;
        }
    }
    return baseSigma * w;
}

vec4 sampleBackdrop(vec2 uv, float lod, vec4 clampRect) {
    return textureLod(source, clamp(uv, clampRect.xy, clampRect.zw), lod);
}

vec3 unpremultiplySafe(vec4 color) {
    return color.rgb / max(color.a, kEps);
}

vec3 applyColorMatrix3x4(vec3 rgb, vec4 row0, vec4 row1, vec4 row2) {
    return vec3(dot(rgb, row0.xyz), dot(rgb, row1.xyz), dot(rgb, row2.xyz)) + vec3(row0.w, row1.w, row2.w);
}

vec3 applyLuminanceCeiling(vec3 rgb, float maxLuma) {
    if (maxLuma >= 0.9999) {
        return rgb;
    }
    float luma = max(dot(rgb, kRec709Luma), 0.0);
    float scale = maxLuma / max(maxLuma + (1.0 - maxLuma) * luma, kEps);
    return rgb * scale;
}

vec3 applyFaceTransfer(vec3 rgb) {
    vec3 rolled = applyLuminanceCeiling(rgb, params.faceAndClamp.y);
    return applyColorMatrix3x4(rolled, params.faceMatrix0, params.faceMatrix1, params.faceMatrix2);
}

vec4 sampleSpectralDispersion(vec2 center, vec2 offset, float lod, vec4 clampRect) {
    if (dot(offset, offset) < 1e-12) {
        return sampleBackdrop(center, lod, clampRect);
    }
    const float taps[5] = float[5](-1.0, -0.5, 0.0, 0.5, 1.0);
    const vec3 weights[5] = vec3[5](
        vec3(0.00, 0.00, 0.65),
        vec3(0.00, 0.25, 0.35),
        vec3(0.00, 0.50, 0.00),
        vec3(0.35, 0.25, 0.00),
        vec3(0.65, 0.00, 0.00)
    );
    vec3 accumRGB = vec3(0.0);
    float accumAlpha = 0.0;
    for (int i = 0; i < 5; ++i) {
        vec4 s = sampleBackdrop(center + taps[i] * offset, lod, clampRect);
        accumRGB += unpremultiplySafe(s) * weights[i];
        accumAlpha += s.a;
    }
    float meanAlpha = accumAlpha * 0.2;
    return vec4(accumRGB * meanAlpha, meanAlpha);
}

float evaluateRimHighlight(GlassSurface surface) {
    float height = params.rimGeometry.x;
    float amount = params.rimGeometry.w;
    if (height <= 0.0 || amount <= 0.0 || surface.shapeWeight <= 0.0) {
        return 0.0;
    }
    float offset = params.rimGeometry.y;
    float shifted = offset + surface.distance;
    float depth = -shifted;
    float halfWidth = surface.aaWidth * 0.5;
    bool exteriorStroke = (offset < 0.0) && (abs(height + offset) < 1e-3);
    if (shifted >= halfWidth || (exteriorStroke ? (surface.coverage >= 1.0) : (depth >= height + halfWidth))) {
        return 0.0;
    }
    float invWidth = 1.0 / surface.aaWidth;
    float outerEdge = saturate(depth * invWidth + 0.5);
    float innerEdge = 1.0 - surface.coverage;
    float radial = 1.0;
    if (!exteriorStroke) {
        innerEdge = saturate((height - depth) * invWidth + 0.5);
        float t = 1.0 - saturate(depth / height);
        radial = t * t * (3.0 - 2.0 * t);
    }
    float envelope = radial * surface.shapeWeight * innerEdge * outerEdge;

    float cosSpread = params.rimGeometry.z;
    float alignment = abs(dot(params.directions.zw, surface.normal));
    float lobe = saturate((alignment - cosSpread) / max(1.0 - cosSpread, kEps));
    float angular = pow(lobe, 1.0 + amount);
    return envelope * angular;
}

float evaluateRingShadow(GlassSurface surface) {
    float opacity = params.ringStyle.x;
    float interiorMask = params.ringStyle.y;
    if (opacity <= 0.0 || (surface.coverage <= 0.0 && interiorMask >= 1.0)) {
        return 0.0;
    }
    float invRadius = 1.0 / max(params.ringGeometry.w, kEps);
    float r0 = surface.ringField.x * invRadius;
    float r1 = r0 + params.ringGeometry.z * invRadius;
    float band = saturate(
        gaussianShadowFalloff(r0 * kInverseSqrt2) - gaussianShadowFalloff(r1 * kInverseSqrt2)
    );
    return opacity * surface.ringField.y * band * mix(1.0, surface.coverage, interiorMask);
}

vec4 evaluateDropShadow(GlassSurface surface, bool skipsBaseLevel, out float shadowCoverage) {
    shadowCoverage = 0.0;
    if (surface.coverage >= 1.0 || params.shadowGeometry.w <= 0.0) {
        return vec4(0.0);
    }
    float invRadius = 1.0 / max(params.shadowGeometry.z, kEps);
    float falloff = gaussianShadowFalloff(surface.shadowField.x * invRadius);
    shadowCoverage = falloff * surface.shadowField.y * params.shadowGeometry.w;

    float contribution = params.shadowBlend.x;
    float fillAlpha = params.shadowBlend.y;
    vec4 shadowTint;
    if (contribution > kEps) {
        float shift = bevelDisplacement(
            -surface.distance, params.shadowBackdrop.z, params.shadowBackdrop.x, params.shadowBackdrop.y
        );
        vec2 readUV = surface.sourceUV + shift * surface.uvAxis;
        float lod = blurSigmaToLod(params.shadowBackdrop.w, skipsBaseLevel);
        vec3 straight = unpremultiplySafe(sampleBackdrop(readUV, lod, surface.sourceClamp));
        vec3 matrixRGB = vec3(
            dot(straight, params.shadowMatrix0.xyz),
            dot(straight, params.shadowMatrix1.xyz),
            dot(straight, params.shadowMatrix2.xyz)
        ) * contribution + vec3(params.shadowMatrix0.w, params.shadowMatrix1.w, params.shadowMatrix2.w);
        shadowTint = vec4(matrixRGB, mix(fillAlpha, 1.0, contribution));
    } else {
        shadowTint = vec4(params.shadowMatrix0.w, params.shadowMatrix1.w, params.shadowMatrix2.w, fillAlpha);
    }
    return shadowTint * shadowCoverage;
}

vec4 evaluateFaceLayer(GlassSurface surface) {
    if (surface.coverage <= 0.0) {
        return vec4(0.0);
    }
    uint f = params.flags.x;
    bool hasRefraction = (f & kGlassFlagRefraction) != 0u;
    bool hasBlurFill = (f & kGlassFlagBlurFill) != 0u;
    bool hasBleed = (f & kGlassFlagBleed) != 0u;
    bool hasDispersion = (f & kGlassFlagDispersion) != 0u;
    bool skipsBaseLevel = (f & kGlassFlagSkipsBaseLevel) != 0u;

    float depth = -surface.distance;
    float baseSigma = params.outerAndBlur.w;
    vec4 primarySample;

    if (hasRefraction || hasDispersion) {
        float innerShift = bevelDisplacement(depth, 0.0, params.refraction.x, params.refraction.y);
        float sigma = evaluateLayeredBlurSigma(surface.distance + innerShift, params.blurDistances, params.blurWidths, baseSigma);
        float lod = blurSigmaToLod(sigma, skipsBaseLevel);
        vec2 refractedUV = surface.sourceUV + innerShift * surface.uvAxis;
        if (hasDispersion) {
            float amp = bevelDisplacement(depth, params.dispersion.z, params.dispersion.x, params.dispersion.y);
            vec2 dispDir = dispersionAxisUV(surface.normal, params.directions.xy, params.uvMatrix);
            primarySample = sampleSpectralDispersion(refractedUV, amp * dispDir, lod, surface.sourceClamp);
        } else {
            primarySample = sampleBackdrop(refractedUV, lod, surface.sourceClamp);
        }
    } else {
        float lod = blurSigmaToLod(baseSigma * params.blurWidths.x, skipsBaseLevel);
        primarySample = sampleBackdrop(surface.sourceUV, lod, surface.sourceClamp);
    }

    vec4 face = vec4(unpremultiplySafe(primarySample), 1.0);

    if (hasBlurFill) {
        float fillLod = blurSigmaToLod(params.blurFill.x, skipsBaseLevel);
        vec3 fillRGB = unpremultiplySafe(sampleBackdrop(surface.sourceUV, fillLod, surface.sourceClamp));
        float darken = params.blurFill.y;
        float lighten = params.blurFill.z;
        vec3 blended =
            lighten * max(face.rgb, fillRGB) + darken * min(face.rgb, fillRGB) + (1.0 - darken - lighten) * face.rgb;
        face = vec4(mix(blended, fillRGB, params.blurFill.w), 1.0);
    }

    if (hasRefraction && params.outerAndBlur.z > 0.0) {
        float mixFactor = hermiteRamp(surface.distance, params.outerAndBlur.x, params.outerAndBlur.y);
        if (mixFactor > 0.0) {
            float outerShift = bevelDisplacement(depth, 0.0, params.refraction.z, params.refraction.w);
            float outerSigma =
                evaluateLayeredBlurSigma(surface.distance + outerShift, params.blurDistances, params.blurWidths, baseSigma);
            vec2 outerUV = surface.sourceUV + outerShift * surface.uvAxis;
            vec4 outerSample =
                sampleBackdrop(outerUV, blurSigmaToLod(outerSigma, skipsBaseLevel), surface.sourceClamp);
            face = mix(face, vec4(unpremultiplySafe(outerSample), outerSample.a), params.outerAndBlur.z * mixFactor);
        }
    }

    float faceOpacity = params.faceAndClamp.x;
    if (faceOpacity > 0.0) {
        face = vec4(mix(face.rgb, applyFaceTransfer(face.rgb), faceOpacity), face.a);
    }

    if (hasBleed) {
        float band = hermiteRamp(surface.distance, params.bleedBand.x, params.bleedBand.y);
        if (band > 0.0) {
            float bleedShift = bevelDisplacement(depth, 0.0, params.bleedParams.x, params.bleedParams.y);
            vec2 bleedUV = surface.sourceUV + bleedShift * surface.uvAxis;
            float bleedLod = blurSigmaToLod(params.bleedParams.z, skipsBaseLevel);
            vec3 bleedSrc = unpremultiplySafe(sampleBackdrop(bleedUV, bleedLod, surface.sourceClamp));
            vec3 bleedRGB = applyColorMatrix3x4(bleedSrc, params.bleedMatrix0, params.bleedMatrix1, params.bleedMatrix2);
            float luma = saturate(dot(face.rgb, kRec709Luma));
            float tone = params.bleedBand.z > 0.5 ? luma : (1.0 - luma);
            float weight = band * (tone * tone * tone) * params.bleedParams.w;
            face = vec4(mix(face.rgb, bleedRGB, weight), face.a);
        }
    }

    return face;
}

vec4 applyRimLighting(vec4 composited, float highlight, GlassSurface surface) {
    vec3 rgb = composited.rgb;
    vec3 backdrop = vec3(0.0);
    if (composited.a < 1.0) {
        backdrop = unpremultiplySafe(sampleBackdrop(surface.sourceUV, 0.0, surface.sourceClamp));
        vec3 exterior = backdrop;
        float faceOpacity = params.faceAndClamp.x;
        if (faceOpacity > 0.0) {
            vec3 transferred = applyFaceTransfer(backdrop);
            exterior = mix(backdrop, transferred, faceOpacity * highlight);
        }
        rgb = exterior * (1.0 - composited.a) + composited.rgb;
    }
    float bias = params.rimStyle.x * highlight;
    vec3 lit = bias < 0.0 ? (rgb * exp(2.0 * bias)) : (vec3(1.0) - (vec3(1.0) - rgb) * exp(-2.0 * bias));
    float extension = params.rimStyle.y * highlight;
    float litAlpha = composited.a + (1.0 - composited.a) * extension;
    return vec4(lit - (1.0 - litAlpha) * backdrop, litAlpha);
}

vec4 applyToneHoldAndClamp(vec4 color, float distance, float edrScale) {
    if (params.toneHold.x > 0.0) {
        float holdRamp = 1.0 - hermiteRamp(distance, params.toneHold.y, params.toneHold.z);
        float clampedAlpha = saturate(color.a);
        vec4 held = vec4(params.toneHold.w * unpremultiplySafe(color) * clampedAlpha, clampedAlpha);
        color = mix(color, held, holdRamp * params.toneHold.x);
    }
    float clampLimit = params.faceAndClamp.z;
    if (clampLimit > 0.0) {
        vec3 straight = unpremultiplySafe(color);
        if (params.faceAndClamp.w > 0.5) {
            float peak = max(max(straight.x, straight.y), straight.z);
            if (peak > clampLimit) {
                straight *= clampLimit / peak;
            }
        } else {
            straight = clamp(straight, vec3(0.0), vec3(clampLimit));
        }
        color = vec4(straight * color.a, color.a);
    }
    return vec4(edrScale * color.rgb, color.a);
}

vec4 shadeGlassBackground(GlassSurface surface) {
    uint f = params.flags.x;
    bool hasRim = (f & kGlassFlagRimHighlight) != 0u;
    bool hasRing = (f & kGlassFlagRingShadow) != 0u;
    bool hasShadow = (f & kGlassFlagDropShadow) != 0u;
    bool skipsBaseLevel = (f & kGlassFlagSkipsBaseLevel) != 0u;

    float highlight = hasRim ? evaluateRimHighlight(surface) : 0.0;
    float ring = hasRing ? evaluateRingShadow(surface) : 0.0;

    float shadowCoverage = 0.0;
    vec4 shadow = hasShadow ? evaluateDropShadow(surface, skipsBaseLevel, shadowCoverage) : vec4(0.0);
    if (surface.coverage <= 0.0 && shadowCoverage < kEps && highlight < kEps && ring < kEps) {
        return vec4(0.0);
    }

    vec4 face = evaluateFaceLayer(surface);
    vec4 composited = mix(shadow, face, surface.coverage);
    if (hasRing && ring > 0.0) {
        composited = composited * (1.0 - ring) + vec4(0.0, 0.0, 0.0, ring);
    }
    if (hasRim && highlight > kEps) {
        composited = applyRimLighting(composited, highlight, surface);
    }
    return applyToneHoldAndClamp(composited, surface.distance, surface.edrScale);
}

#if IPR_GLASS_KIND == 0

void main() {
    vec2 position = gl_FragCoord.xy;
    bool visible = glassInsideQuad(position);
    vec2 shapeUV = position * glassDraw.shapeMap.xy + glassDraw.shapeMap.zw;
    vec4 shapeClamp = glassDraw.shapeClamp;
    vec4 field = texture(shape, clamp(shapeUV, shapeClamp.xy, shapeClamp.zw));
    float d = field.x;
    float fw = max(fwidth(d), kWidthFloor);
    if (!visible) {
        outColor = vec4(0.0);
        return;
    }
    float cov = field.w * saturate(-d / fw + 0.5);
    vec2 shadowField = vec2(0.0);
    if ((params.flags.x & kGlassFlagDropShadow) != 0u && cov < 1.0) {
        shadowField = texture(shape, clamp(shapeUV + params.shadowGeometry.xy, shapeClamp.xy, shapeClamp.zw)).xw;
    }
    vec2 ringField = vec2(0.0);
    if ((params.flags.x & kGlassFlagRingShadow) != 0u && (cov > 0.0 || params.ringStyle.y < 1.0)) {
        ringField = texture(shape, clamp(shapeUV + params.ringGeometry.xy, shapeClamp.xy, shapeClamp.zw)).xw;
    }
    vec2 normal = field.yz;
    GlassSurface surface = GlassSurface(
        glassSourcePoint(position),
        shadowField,
        ringField,
        d,
        fw,
        normal,
        cov,
        field.w,
        projectNormalToUV(normal, params.uvMatrix),
        glassDraw.sourceClamp,
        glassDraw.edrScale
    );
    outColor = shadeGlassBackground(surface);
}

#else

void main() {
    vec2 position = gl_FragCoord.xy;
    vec2 sdfPoint = glassSDFPoint(position);
    vec2 sourceUV = glassSourcePoint(position);
    GlassPartRegion part = glassPartRegion(sdfPoint);
    vec4 element = glassElement(sdfPoint, part.useBox, part.perCorner);
    float rawWidth = max(fwidth(element.x), kWidthFloor);
    if (!part.visible) {
        outColor = vec4(0.0);
        return;
    }
    bool insideElement = part.insideElement;
    float d = insideElement ? element.x : 0.0;
    vec2 normal = insideElement ? element.yz : vec2(0.0);
    float fw = insideElement ? rawWidth : kWidthFloor;
    float cov = insideElement ? (element.w * saturate(-d / fw + 0.5)) : 0.0;

    vec2 shadowField = vec2(0.0);
    if ((params.flags.x & kGlassFlagDropShadow) != 0u && cov < 1.0) {
        shadowField = glassElement(sdfPoint + params.shadowGeometry.xy, false, part.perCorner).xw;
    }
    vec2 ringField = vec2(0.0);
    if ((params.flags.x & kGlassFlagRingShadow) != 0u && (cov > 0.0 || params.ringStyle.y < 1.0)) {
        ringField = glassElement(sdfPoint + params.ringGeometry.xy, false, part.perCorner).xw;
    }
    GlassSurface surface = GlassSurface(
        sourceUV,
        shadowField,
        ringField,
        d,
        fw,
        normal,
        cov,
        insideElement ? 1.0 : 0.0,
        projectNormalToUV(normal, params.uvMatrix),
        glassDraw.sourceClamp,
        glassDraw.edrScale
    );
    outColor = shadeGlassBackground(surface);
}

#endif

#else

vec4 sampleForegroundSource(vec2 position) {
    vec2 uv = position * glassDraw.sourceTextureMap.xy + glassDraw.sourceTextureMap.zw;
    return texture(source, clamp(uv, glassDraw.sourceClamp.xy, glassDraw.sourceClamp.zw));
}

vec4 sampleForegroundDispersion(vec2 center, vec2 offset) {
    if (dot(offset, offset) < 1e-12) {
        vec4 s = sampleForegroundSource(center);
        return vec4(s.rgb / max(s.a, kEps), s.a);
    }
    const float taps[5] = float[5](-1.0, -0.5, 0.0, 0.5, 1.0);
    const vec3 weights[5] = vec3[5](
        vec3(0.00, 0.00, 0.65),
        vec3(0.00, 0.25, 0.35),
        vec3(0.00, 0.50, 0.00),
        vec3(0.35, 0.25, 0.00),
        vec3(0.65, 0.00, 0.00)
    );
    vec3 accumRGB = vec3(0.0);
    float accumAlpha = 0.0;
    for (int i = 0; i < 5; ++i) {
        vec4 s = sampleForegroundSource(center + taps[i] * offset);
        accumRGB += (s.rgb / max(s.a, kEps)) * weights[i];
        accumAlpha += s.a;
    }
    return vec4(accumRGB, accumAlpha * 0.2);
}

vec4 shadeGlassForeground(vec2 sourcePoint, vec4 shapeField, bool visible, float edrScale) {
    float d = shapeField.x;
    float derivativeWidth = fwidth(d);
    if (!visible || shapeField.w < 0.001) {
        return vec4(0.0);
    }
    float coverage = saturate(0.5 - d / max(derivativeWidth, 1e-4)) * shapeField.w;
    float depth = -d;
    vec2 normal = shapeField.yz;

    vec2 refractionAxis = projectNormalToUV(rotate2D(normal, fgParams.directions.xy), fgParams.uvMatrix);
    float refractionMagnitude = bevelDisplacement(
        depth, fgParams.refraction.z, fgParams.refraction.x, fgParams.refraction.y
    );
    vec2 refractedCenter = sourcePoint + refractionMagnitude * refractionAxis;

    vec2 dispersionAxis = dispersionAxisUV(normal, fgParams.directions.zw, fgParams.uvMatrix);
    float dispersionMagnitude = bevelDisplacement(
        depth, fgParams.dispersion.z, fgParams.dispersion.x, fgParams.dispersion.y
    );
    vec2 dispersionOffset = dispersionMagnitude * dispersionAxis;

    vec4 dispersed = sampleForegroundDispersion(refractedCenter, dispersionOffset);
    float alpha = coverage * dispersed.a;
    vec4 premultiplied = vec4(dispersed.rgb * (alpha * edrScale), alpha);
    float edgeSpan = fgParams.edgeFade.y - fgParams.edgeFade.x;
    float edgeRamp = abs(edgeSpan) > kEps
        ? saturate((d - fgParams.edgeFade.x) / edgeSpan)
        : (d >= fgParams.edgeFade.x ? 1.0 : 0.0);
    float edgeMaskOpacity = mix(fgParams.edgeFade.z, fgParams.edgeFade.w, edgeRamp);
    return (1.0 - edgeMaskOpacity) * premultiplied;
}

#if IPR_GLASS_KIND == 2

void main() {
    vec2 position = gl_FragCoord.xy;
    vec2 shapeUV = position * glassDraw.shapeMap.xy + glassDraw.shapeMap.zw;
    vec4 field = texture(shape, clamp(shapeUV, glassDraw.shapeClamp.xy, glassDraw.shapeClamp.zw));
    outColor = shadeGlassForeground(glassSourcePoint(position), field, glassInsideQuad(position), glassDraw.edrScale);
}

#else

void main() {
    vec2 position = gl_FragCoord.xy;
    vec2 sdfPoint = glassSDFPoint(position);
    GlassPartRegion part = glassPartRegion(sdfPoint);
    vec4 field = glassElement(sdfPoint, part.useBox, part.perCorner);
    outColor = shadeGlassForeground(glassSourcePoint(position), field, part.visible, glassDraw.edrScale);
}

#endif

#endif
