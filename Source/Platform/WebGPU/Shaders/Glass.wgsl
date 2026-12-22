//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

struct GlassBackgroundParams {
    uvMatrix: vec4f,
    refraction: vec4f,
    outerAndBlur: vec4f,
    blurDistances: vec4f,
    blurWidths: vec4f,
    blurFill: vec4f,
    faceMatrix0: vec4f,
    faceMatrix1: vec4f,
    faceMatrix2: vec4f,
    faceAndClamp: vec4f,
    bleedMatrix0: vec4f,
    bleedMatrix1: vec4f,
    bleedMatrix2: vec4f,
    bleedParams: vec4f,
    bleedBand: vec4f,
    dispersion: vec4f,
    directions: vec4f,
    rimGeometry: vec4f,
    rimStyle: vec4f,
    ringGeometry: vec4f,
    ringStyle: vec4f,
    shadowGeometry: vec4f,
    shadowBackdrop: vec4f,
    shadowMatrix0: vec4f,
    shadowMatrix1: vec4f,
    shadowMatrix2: vec4f,
    shadowBlend: vec4f,
    toneHold: vec4f,
    flags: vec4u,
}

struct GlassDrawUniforms {
    field: SDFFieldInput,
    sourceMap: vec4f,
    sourceTextureMap: vec4f,
    sourceClamp: vec4f,
    shapeMap: vec4f,
    shapeClamp: vec4f,
    quad: vec4f,
    partHalfExtent: vec2f,
    partInner: vec2f,
    outerRect: vec4f,
    perCorner: i32,
    nineParts: i32,
    drawsCenter: i32,
    outerParts: i32,
    edrScale: f32,
}

struct GlassForegroundParams {
    uvMatrix: vec4f,
    refraction: vec4f,
    dispersion: vec4f,
    directions: vec4f,
    edgeFade: vec4f,
}

@group(0) @binding(0) var source: texture_2d<f32>;
@group(0) @binding(1) var shape: texture_2d<f32>;
@group(0) @binding(2) var sourceSampler: sampler;
@group(0) @binding(3) var shapeSampler: sampler;
@group(0) @binding(4) var<storage, read> params: GlassBackgroundParams;
@group(0) @binding(5) var<storage, read> glassDraw: GlassDrawUniforms;
@group(0) @binding(6) var<storage, read> fgParams: GlassForegroundParams;

@vertex
fn glassVertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
    let corner = vec2f(f32(index & 1u), f32((index >> 1u) & 1u));
    return vec4f(corner * 2.0 - 1.0, 0.0, 1.0);
}

// MARK: - Shared optical helpers

const kGlassEps: f32 = 1e-6;
const kGlassWidthFloor: f32 = 1e-4;
const kGlassInverseSqrt2: f32 = 0.70710678;
const kRec709Luma: vec3f = vec3f(0.2126, 0.7152, 0.0722);

const kGlassFlagRefraction: u32 = 1u << 0u;
const kGlassFlagBlurFill: u32 = 1u << 1u;
const kGlassFlagBleed: u32 = 1u << 2u;
const kGlassFlagRimHighlight: u32 = 1u << 3u;
const kGlassFlagRingShadow: u32 = 1u << 4u;
const kGlassFlagDropShadow: u32 = 1u << 5u;
const kGlassFlagDispersion: u32 = 1u << 6u;
const kGlassFlagSkipsBaseLevel: u32 = 1u << 7u;

fn rotate2D(v: vec2f, cs: vec2f) -> vec2f {
    return vec2f(cs.x * v.x - cs.y * v.y, cs.y * v.x + cs.x * v.y);
}

fn projectNormalToUV(normal: vec2f, uvMatrix: vec4f) -> vec2f {
    return vec2f(dot(uvMatrix.xy, normal), dot(uvMatrix.zw, normal));
}

fn dispersionAxisUV(normal: vec2f, dirCS: vec2f, uvMatrix: vec4f) -> vec2f {
    let tangent = vec2f(-normal.y, normal.x);
    return projectNormalToUV(tangent * dirCS.x + normal * dirCS.y, uvMatrix);
}

fn bevelDisplacement(depth: f32, offset: f32, amount: f32, height: f32) -> f32 {
    if (amount == 0.0) {
        return 0.0;
    }
    let effectiveDepth = depth - offset;
    if (height <= 0.0) {
        return select(0.0, amount, effectiveDepth <= 0.0);
    }
    let u = saturate(effectiveDepth / height);
    return amount * (1.0 - sqrt(max(0.0, u * (2.0 - u))));
}

// Rational approximation to erfc(x) (Abramowitz & Stegun 7.1.26).
fn glassComplementaryErrorApprox(x: f32) -> f32 {
    let ax = abs(x);
    let t = 1.0 / (1.0 + 0.3275911 * ax);
    let poly =
        ((((1.061405429 * t - 1.453152027) * t + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t;
    let tail = poly * exp(-ax * ax);
    return select(2.0 - tail, tail, x >= 0.0);
}

fn glassGaussianShadowFalloff(z: f32) -> f32 {
    let clamped = clamp(z, -2.0, 2.0);
    let erfMag = 1.0 - glassComplementaryErrorApprox(abs(clamped));
    let signedErf = select(-erfMag, erfMag, clamped >= 0.0);
    return saturate(0.5 - 0.5023498 * signedErf);
}

// MARK: - Shape mapping

fn glassElement(p: vec2f, useBox: bool, perCorner: bool) -> vec4f {
    let field = glassDraw.field;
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
    visible: bool,
    insideElement: bool,
    useBox: bool,
    perCorner: bool,
}

fn glassPartRegion(p: vec2f) -> GlassPartRegion {
    let a = abs(p);
    let perCorner = glassDraw.perCorner != 0;
    if (any(a > glassDraw.partHalfExtent)) {
        let inOuter = glassDraw.outerParts != 0 && all(p >= glassDraw.outerRect.xy) && all(p <= glassDraw.outerRect.zw);
        return GlassPartRegion(inOuter, false, false, perCorner);
    }
    if (glassDraw.nineParts == 0) {
        return GlassPartRegion(true, true, false, perCorner);
    }
    let cornerX = a.x >= glassDraw.partInner.x;
    let cornerY = a.y >= glassDraw.partInner.y;
    if (cornerX && cornerY) {
        return GlassPartRegion(true, true, false, perCorner);
    }
    if (!cornerX && !cornerY && glassDraw.drawsCenter == 0) {
        return GlassPartRegion(false, true, true, perCorner);
    }
    return GlassPartRegion(true, true, true, perCorner);
}

fn glassSourcePoint(position: vec2f) -> vec2f {
    return position * glassDraw.sourceMap.xy + glassDraw.sourceMap.zw;
}

fn glassInsideQuad(position: vec2f) -> bool {
    return all(position >= glassDraw.quad.xy) && all(position < glassDraw.quad.zw);
}

fn glassSDFPoint(position: vec2f) -> vec2f {
    let field = glassDraw.field;
    return vec2f(dot(field.elementMatrix.xz, position), dot(field.elementMatrix.yw, position)) + field.elementOffset;
}

// MARK: - Glass background optical pipeline

struct GlassSurface {
    sourceUV: vec2f,
    shadowField: vec2f,
    ringField: vec2f,
    distance: f32,
    aaWidth: f32,
    normal: vec2f,
    coverage: f32,
    shapeWeight: f32,
    uvAxis: vec2f,
    sourceClamp: vec4f,
    edrScale: f32,
}

fn hermiteRamp(x: f32, edge0: f32, edge1: f32) -> f32 {
    let span = edge1 - edge0;
    if (abs(span) < kGlassEps) {
        return select(0.0, 1.0, x >= edge0);
    }
    let t = saturate((x - edge0) / span);
    return t * t * (3.0 - 2.0 * t);
}

fn blurSigmaToLod(sigma: f32, skipsBaseLevel: bool) -> f32 {
    if (sigma <= 0.0) {
        return 0.0;
    }
    let baseOffset = select(1.0, 0.25, skipsBaseLevel);
    return 0.5 * log2(max(1.0, baseOffset + (12.0 / 11.0) * sigma * sigma));
}

fn evaluateLayeredBlurSigma(d: f32, dists: vec4f, widths: vec4f, baseSigma: f32) -> f32 {
    var w = widths.x;
    if (d > dists.x) {
        if (d < dists.y) {
            let span = dists.y - dists.x;
            w = select(widths.y, mix(widths.x, widths.y, (d - dists.x) / span), span > kGlassEps);
        } else if (d < dists.z) {
            let span = dists.z - dists.y;
            w = select(widths.z, mix(widths.y, widths.z, (d - dists.y) / span), span > kGlassEps);
        } else if (d < dists.w) {
            let span = dists.w - dists.z;
            w = select(widths.w, mix(widths.z, widths.w, (d - dists.z) / span), span > kGlassEps);
        } else {
            w = widths.w;
        }
    }
    return baseSigma * w;
}

fn sampleBackdrop(uv: vec2f, lod: f32, clampRect: vec4f) -> vec4f {
    return textureSampleLevel(source, sourceSampler, clamp(uv, clampRect.xy, clampRect.zw), lod);
}

fn unpremultiplySafe(color: vec4f) -> vec3f {
    return color.rgb / max(color.a, kGlassEps);
}

fn applyColorMatrix3x4(rgb: vec3f, row0: vec4f, row1: vec4f, row2: vec4f) -> vec3f {
    return vec3f(dot(rgb, row0.xyz), dot(rgb, row1.xyz), dot(rgb, row2.xyz)) + vec3f(row0.w, row1.w, row2.w);
}

fn applyLuminanceCeiling(rgb: vec3f, maxLuma: f32) -> vec3f {
    if (maxLuma >= 0.9999) {
        return rgb;
    }
    let luma = max(dot(rgb, kRec709Luma), 0.0);
    let scale = maxLuma / max(maxLuma + (1.0 - maxLuma) * luma, kGlassEps);
    return rgb * scale;
}

fn applyFaceTransfer(rgb: vec3f) -> vec3f {
    let rolled = applyLuminanceCeiling(rgb, params.faceAndClamp.y);
    return applyColorMatrix3x4(rolled, params.faceMatrix0, params.faceMatrix1, params.faceMatrix2);
}

fn sampleSpectralDispersion(center: vec2f, offset: vec2f, lod: f32, clampRect: vec4f) -> vec4f {
    if (dot(offset, offset) < 1e-12) {
        return sampleBackdrop(center, lod, clampRect);
    }
    let taps = array<f32, 5>(-1.0, -0.5, 0.0, 0.5, 1.0);
    let weights = array<vec3f, 5>(
        vec3f(0.00, 0.00, 0.65),
        vec3f(0.00, 0.25, 0.35),
        vec3f(0.00, 0.50, 0.00),
        vec3f(0.35, 0.25, 0.00),
        vec3f(0.65, 0.00, 0.00)
    );
    var accumRGB = vec3f(0.0);
    var accumAlpha = 0.0;
    for (var i: i32 = 0; i < 5; i += 1) {
        let s = sampleBackdrop(center + taps[i] * offset, lod, clampRect);
        accumRGB += unpremultiplySafe(s) * weights[i];
        accumAlpha += s.a;
    }
    let meanAlpha = accumAlpha * 0.2;
    return vec4f(accumRGB * meanAlpha, meanAlpha);
}

fn evaluateRimHighlight(surface: GlassSurface) -> f32 {
    let height = params.rimGeometry.x;
    let amount = params.rimGeometry.w;
    if (height <= 0.0 || amount <= 0.0 || surface.shapeWeight <= 0.0) {
        return 0.0;
    }
    let offset = params.rimGeometry.y;
    let shifted = offset + surface.distance;
    let depth = -shifted;
    let halfWidth = surface.aaWidth * 0.5;
    let exteriorStroke = (offset < 0.0) && (abs(height + offset) < 1e-3);
    if (shifted >= halfWidth || select(depth >= height + halfWidth, surface.coverage >= 1.0, exteriorStroke)) {
        return 0.0;
    }
    let invWidth = 1.0 / surface.aaWidth;
    let outerEdge = saturate(depth * invWidth + 0.5);
    var innerEdge = 1.0 - surface.coverage;
    var radial = 1.0;
    if (!exteriorStroke) {
        innerEdge = saturate((height - depth) * invWidth + 0.5);
        let t = 1.0 - saturate(depth / height);
        radial = t * t * (3.0 - 2.0 * t);
    }
    let envelope = radial * surface.shapeWeight * innerEdge * outerEdge;

    let cosSpread = params.rimGeometry.z;
    let alignment = abs(dot(params.directions.zw, surface.normal));
    let lobe = saturate((alignment - cosSpread) / max(1.0 - cosSpread, kGlassEps));
    let angular = pow(lobe, 1.0 + amount);
    return envelope * angular;
}

fn evaluateRingShadow(surface: GlassSurface) -> f32 {
    let opacity = params.ringStyle.x;
    let interiorMask = params.ringStyle.y;
    if (opacity <= 0.0 || (surface.coverage <= 0.0 && interiorMask >= 1.0)) {
        return 0.0;
    }
    let invRadius = 1.0 / max(params.ringGeometry.w, kGlassEps);
    let r0 = surface.ringField.x * invRadius;
    let r1 = r0 + params.ringGeometry.z * invRadius;
    let band = saturate(
        glassGaussianShadowFalloff(r0 * kGlassInverseSqrt2) - glassGaussianShadowFalloff(r1 * kGlassInverseSqrt2)
    );
    return opacity * surface.ringField.y * band * mix(1.0, surface.coverage, interiorMask);
}

fn evaluateDropShadow(surface: GlassSurface, skipsBaseLevel: bool, shadowCoverageOut: ptr<function, f32>) -> vec4f {
    *shadowCoverageOut = 0.0;
    if (surface.coverage >= 1.0 || params.shadowGeometry.w <= 0.0) {
        return vec4f(0.0);
    }
    let invRadius = 1.0 / max(params.shadowGeometry.z, kGlassEps);
    let falloff = glassGaussianShadowFalloff(surface.shadowField.x * invRadius);
    let shadowCoverage = falloff * surface.shadowField.y * params.shadowGeometry.w;
    *shadowCoverageOut = shadowCoverage;

    let contribution = params.shadowBlend.x;
    let fillAlpha = params.shadowBlend.y;
    var shadowTint: vec4f;
    if (contribution > kGlassEps) {
        let shift = bevelDisplacement(
            -surface.distance, params.shadowBackdrop.z, params.shadowBackdrop.x, params.shadowBackdrop.y
        );
        let readUV = surface.sourceUV + shift * surface.uvAxis;
        let lod = blurSigmaToLod(params.shadowBackdrop.w, skipsBaseLevel);
        let straight = unpremultiplySafe(sampleBackdrop(readUV, lod, surface.sourceClamp));
        let matrixRGB = vec3f(
            dot(straight, params.shadowMatrix0.xyz),
            dot(straight, params.shadowMatrix1.xyz),
            dot(straight, params.shadowMatrix2.xyz)
        ) * contribution + vec3f(params.shadowMatrix0.w, params.shadowMatrix1.w, params.shadowMatrix2.w);
        shadowTint = vec4f(matrixRGB, mix(fillAlpha, 1.0, contribution));
    } else {
        shadowTint = vec4f(params.shadowMatrix0.w, params.shadowMatrix1.w, params.shadowMatrix2.w, fillAlpha);
    }
    return shadowTint * shadowCoverage;
}

fn evaluateFaceLayer(surface: GlassSurface) -> vec4f {
    if (surface.coverage <= 0.0) {
        return vec4f(0.0);
    }
    let f = params.flags.x;
    let hasRefraction = (f & kGlassFlagRefraction) != 0u;
    let hasBlurFill = (f & kGlassFlagBlurFill) != 0u;
    let hasBleed = (f & kGlassFlagBleed) != 0u;
    let hasDispersion = (f & kGlassFlagDispersion) != 0u;
    let skipsBaseLevel = (f & kGlassFlagSkipsBaseLevel) != 0u;

    let depth = -surface.distance;
    let baseSigma = params.outerAndBlur.w;
    var primarySample: vec4f;

    if (hasRefraction || hasDispersion) {
        let innerShift = bevelDisplacement(depth, 0.0, params.refraction.x, params.refraction.y);
        let sigma = evaluateLayeredBlurSigma(surface.distance + innerShift, params.blurDistances, params.blurWidths, baseSigma);
        let lod = blurSigmaToLod(sigma, skipsBaseLevel);
        let refractedUV = surface.sourceUV + innerShift * surface.uvAxis;
        if (hasDispersion) {
            let amp = bevelDisplacement(depth, params.dispersion.z, params.dispersion.x, params.dispersion.y);
            let dispDir = dispersionAxisUV(surface.normal, params.directions.xy, params.uvMatrix);
            primarySample = sampleSpectralDispersion(refractedUV, amp * dispDir, lod, surface.sourceClamp);
        } else {
            primarySample = sampleBackdrop(refractedUV, lod, surface.sourceClamp);
        }
    } else {
        let lod = blurSigmaToLod(baseSigma * params.blurWidths.x, skipsBaseLevel);
        primarySample = sampleBackdrop(surface.sourceUV, lod, surface.sourceClamp);
    }

    var face = vec4f(unpremultiplySafe(primarySample), 1.0);

    if (hasBlurFill) {
        let fillLod = blurSigmaToLod(params.blurFill.x, skipsBaseLevel);
        let fillRGB = unpremultiplySafe(sampleBackdrop(surface.sourceUV, fillLod, surface.sourceClamp));
        let darken = params.blurFill.y;
        let lighten = params.blurFill.z;
        let blended =
            lighten * max(face.rgb, fillRGB) + darken * min(face.rgb, fillRGB) + (1.0 - darken - lighten) * face.rgb;
        face = vec4f(mix(blended, fillRGB, params.blurFill.w), 1.0);
    }

    if (hasRefraction && params.outerAndBlur.z > 0.0) {
        let mixFactor = hermiteRamp(surface.distance, params.outerAndBlur.x, params.outerAndBlur.y);
        if (mixFactor > 0.0) {
            let outerShift = bevelDisplacement(depth, 0.0, params.refraction.z, params.refraction.w);
            let outerSigma =
                evaluateLayeredBlurSigma(surface.distance + outerShift, params.blurDistances, params.blurWidths, baseSigma);
            let outerUV = surface.sourceUV + outerShift * surface.uvAxis;
            let outerSample =
                sampleBackdrop(outerUV, blurSigmaToLod(outerSigma, skipsBaseLevel), surface.sourceClamp);
            face = mix(face, vec4f(unpremultiplySafe(outerSample), outerSample.a), params.outerAndBlur.z * mixFactor);
        }
    }

    let faceOpacity = params.faceAndClamp.x;
    if (faceOpacity > 0.0) {
        face = vec4f(mix(face.rgb, applyFaceTransfer(face.rgb), faceOpacity), face.a);
    }

    if (hasBleed) {
        let band = hermiteRamp(surface.distance, params.bleedBand.x, params.bleedBand.y);
        if (band > 0.0) {
            let bleedShift = bevelDisplacement(depth, 0.0, params.bleedParams.x, params.bleedParams.y);
            let bleedUV = surface.sourceUV + bleedShift * surface.uvAxis;
            let bleedLod = blurSigmaToLod(params.bleedParams.z, skipsBaseLevel);
            let bleedSrc = unpremultiplySafe(sampleBackdrop(bleedUV, bleedLod, surface.sourceClamp));
            let bleedRGB = applyColorMatrix3x4(bleedSrc, params.bleedMatrix0, params.bleedMatrix1, params.bleedMatrix2);
            let luma = saturate(dot(face.rgb, kRec709Luma));
            let tone = select(1.0 - luma, luma, params.bleedBand.z > 0.5);
            let weight = band * (tone * tone * tone) * params.bleedParams.w;
            face = vec4f(mix(face.rgb, bleedRGB, weight), face.a);
        }
    }

    return face;
}

fn applyRimLighting(composited: vec4f, highlight: f32, surface: GlassSurface) -> vec4f {
    var rgb = composited.rgb;
    var backdrop = vec3f(0.0);
    if (composited.a < 1.0) {
        backdrop = unpremultiplySafe(sampleBackdrop(surface.sourceUV, 0.0, surface.sourceClamp));
        var exterior = backdrop;
        let faceOpacity = params.faceAndClamp.x;
        if (faceOpacity > 0.0) {
            let transferred = applyFaceTransfer(backdrop);
            exterior = mix(backdrop, transferred, faceOpacity * highlight);
        }
        rgb = exterior * (1.0 - composited.a) + composited.rgb;
    }
    let bias = params.rimStyle.x * highlight;
    let lit = select(vec3f(1.0) - (vec3f(1.0) - rgb) * exp(-2.0 * bias), rgb * exp(2.0 * bias), bias < 0.0);
    let extension = params.rimStyle.y * highlight;
    let litAlpha = composited.a + (1.0 - composited.a) * extension;
    return vec4f(lit - (1.0 - litAlpha) * backdrop, litAlpha);
}

fn applyToneHoldAndClamp(colorIn: vec4f, distance: f32, edrScale: f32) -> vec4f {
    var color = colorIn;
    if (params.toneHold.x > 0.0) {
        let holdRamp = 1.0 - hermiteRamp(distance, params.toneHold.y, params.toneHold.z);
        let clampedAlpha = saturate(color.a);
        let held = vec4f(params.toneHold.w * unpremultiplySafe(color) * clampedAlpha, clampedAlpha);
        color = mix(color, held, holdRamp * params.toneHold.x);
    }
    let clampLimit = params.faceAndClamp.z;
    if (clampLimit > 0.0) {
        var straight = unpremultiplySafe(color);
        if (params.faceAndClamp.w > 0.5) {
            let peak = max(max(straight.x, straight.y), straight.z);
            if (peak > clampLimit) {
                straight *= clampLimit / peak;
            }
        } else {
            straight = clamp(straight, vec3f(0.0), vec3f(clampLimit));
        }
        color = vec4f(straight * color.a, color.a);
    }
    return vec4f(edrScale * color.rgb, color.a);
}

fn shadeGlassBackground(surface: GlassSurface) -> vec4f {
    let f = params.flags.x;
    let hasRim = (f & kGlassFlagRimHighlight) != 0u;
    let hasRing = (f & kGlassFlagRingShadow) != 0u;
    let hasShadow = (f & kGlassFlagDropShadow) != 0u;
    let skipsBaseLevel = (f & kGlassFlagSkipsBaseLevel) != 0u;

    let highlight = select(0.0, evaluateRimHighlight(surface), hasRim);
    let ring = select(0.0, evaluateRingShadow(surface), hasRing);

    var shadowCoverage = 0.0;
    var shadow = vec4f(0.0);
    if (hasShadow) {
        shadow = evaluateDropShadow(surface, skipsBaseLevel, &shadowCoverage);
    }
    if (surface.coverage <= 0.0 && shadowCoverage < kGlassEps && highlight < kGlassEps && ring < kGlassEps) {
        return vec4f(0.0);
    }

    let face = evaluateFaceLayer(surface);
    var composited = mix(shadow, face, surface.coverage);
    if (hasRing && ring > 0.0) {
        composited = composited * (1.0 - ring) + vec4f(0.0, 0.0, 0.0, ring);
    }
    if (hasRim && highlight > kGlassEps) {
        composited = applyRimLighting(composited, highlight, surface);
    }
    return applyToneHoldAndClamp(composited, surface.distance, surface.edrScale);
}

@fragment
fn glassBackgroundFragment(@builtin(position) position: vec4f) -> @location(0) vec4f {
    let p = position.xy;
    let visible = glassInsideQuad(p);
    let shapeUV = p * glassDraw.shapeMap.xy + glassDraw.shapeMap.zw;
    let shapeClamp = glassDraw.shapeClamp;
    let field = textureSampleLevel(shape, shapeSampler, clamp(shapeUV, shapeClamp.xy, shapeClamp.zw), 0.0);
    let d = field.x;
    let fw = max(fwidth(d), kGlassWidthFloor);
    if (!visible) {
        return vec4f(0.0);
    }
    let cov = field.w * saturate(-d / fw + 0.5);
    var shadowField = vec2f(0.0);
    if ((params.flags.x & kGlassFlagDropShadow) != 0u && cov < 1.0) {
        shadowField = textureSampleLevel(shape, shapeSampler, clamp(shapeUV + params.shadowGeometry.xy, shapeClamp.xy, shapeClamp.zw), 0.0).xw;
    }
    var ringField = vec2f(0.0);
    if ((params.flags.x & kGlassFlagRingShadow) != 0u && (cov > 0.0 || params.ringStyle.y < 1.0)) {
        ringField = textureSampleLevel(shape, shapeSampler, clamp(shapeUV + params.ringGeometry.xy, shapeClamp.xy, shapeClamp.zw), 0.0).xw;
    }
    let normal = field.yz;
    let surface = GlassSurface(
        glassSourcePoint(p),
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
    return shadeGlassBackground(surface);
}

@fragment
fn glassBackgroundSDFFragment(@builtin(position) position: vec4f) -> @location(0) vec4f {
    let p = position.xy;
    let sdfPoint = glassSDFPoint(p);
    let sourceUV = glassSourcePoint(p);
    let part = glassPartRegion(sdfPoint);
    let element = glassElement(sdfPoint, part.useBox, part.perCorner);
    let rawWidth = max(fwidth(element.x), kGlassWidthFloor);
    if (!part.visible) {
        return vec4f(0.0);
    }
    let insideElement = part.insideElement;
    let d = select(0.0, element.x, insideElement);
    let normal = select(vec2f(0.0), element.yz, insideElement);
    let fw = select(kGlassWidthFloor, rawWidth, insideElement);
    let cov = select(0.0, element.w * saturate(-d / fw + 0.5), insideElement);

    var shadowField = vec2f(0.0);
    if ((params.flags.x & kGlassFlagDropShadow) != 0u && cov < 1.0) {
        shadowField = glassElement(sdfPoint + params.shadowGeometry.xy, false, part.perCorner).xw;
    }
    var ringField = vec2f(0.0);
    if ((params.flags.x & kGlassFlagRingShadow) != 0u && (cov > 0.0 || params.ringStyle.y < 1.0)) {
        ringField = glassElement(sdfPoint + params.ringGeometry.xy, false, part.perCorner).xw;
    }
    let surface = GlassSurface(
        sourceUV,
        shadowField,
        ringField,
        d,
        fw,
        normal,
        cov,
        select(0.0, 1.0, insideElement),
        projectNormalToUV(normal, params.uvMatrix),
        glassDraw.sourceClamp,
        glassDraw.edrScale
    );
    return shadeGlassBackground(surface);
}

// MARK: - Glass foreground

fn sampleForegroundSource(position: vec2f) -> vec4f {
    let uv = position * glassDraw.sourceTextureMap.xy + glassDraw.sourceTextureMap.zw;
    return textureSampleLevel(source, sourceSampler, clamp(uv, glassDraw.sourceClamp.xy, glassDraw.sourceClamp.zw), 0.0);
}

fn sampleForegroundDispersion(center: vec2f, offset: vec2f) -> vec4f {
    if (dot(offset, offset) < 1e-12) {
        let s = sampleForegroundSource(center);
        return vec4f(s.rgb / max(s.a, kGlassEps), s.a);
    }
    let taps = array<f32, 5>(-1.0, -0.5, 0.0, 0.5, 1.0);
    let weights = array<vec3f, 5>(
        vec3f(0.00, 0.00, 0.65),
        vec3f(0.00, 0.25, 0.35),
        vec3f(0.00, 0.50, 0.00),
        vec3f(0.35, 0.25, 0.00),
        vec3f(0.65, 0.00, 0.00)
    );
    var accumRGB = vec3f(0.0);
    var accumAlpha = 0.0;
    for (var i: i32 = 0; i < 5; i += 1) {
        let s = sampleForegroundSource(center + taps[i] * offset);
        accumRGB += (s.rgb / max(s.a, kGlassEps)) * weights[i];
        accumAlpha += s.a;
    }
    return vec4f(accumRGB, accumAlpha * 0.2);
}

fn shadeGlassForeground(sourcePoint: vec2f, shapeField: vec4f, visible: bool, edrScale: f32) -> vec4f {
    let d = shapeField.x;
    let derivativeWidth = fwidth(d);
    if (!visible || shapeField.w < 0.001) {
        return vec4f(0.0);
    }
    let coverage = saturate(0.5 - d / max(derivativeWidth, 1e-4)) * shapeField.w;
    let depth = -d;
    let normal = shapeField.yz;

    let refractionAxis = projectNormalToUV(rotate2D(normal, fgParams.directions.xy), fgParams.uvMatrix);
    let refractionMagnitude = bevelDisplacement(
        depth, fgParams.refraction.z, fgParams.refraction.x, fgParams.refraction.y
    );
    let refractedCenter = sourcePoint + refractionMagnitude * refractionAxis;

    let dispersionAxis = dispersionAxisUV(normal, fgParams.directions.zw, fgParams.uvMatrix);
    let dispersionMagnitude = bevelDisplacement(
        depth, fgParams.dispersion.z, fgParams.dispersion.x, fgParams.dispersion.y
    );
    let dispersionOffset = dispersionMagnitude * dispersionAxis;

    let dispersed = sampleForegroundDispersion(refractedCenter, dispersionOffset);
    let alpha = coverage * dispersed.a;
    let premultiplied = vec4f(dispersed.rgb * (alpha * edrScale), alpha);
    let edgeSpan = fgParams.edgeFade.y - fgParams.edgeFade.x;
    let edgeRamp = select(
        select(0.0, 1.0, d >= fgParams.edgeFade.x),
        saturate((d - fgParams.edgeFade.x) / edgeSpan),
        abs(edgeSpan) > kGlassEps
    );
    let edgeMaskOpacity = mix(fgParams.edgeFade.z, fgParams.edgeFade.w, edgeRamp);
    return (1.0 - edgeMaskOpacity) * premultiplied;
}

@fragment
fn glassForegroundFragment(@builtin(position) position: vec4f) -> @location(0) vec4f {
    let p = position.xy;
    let shapeUV = p * glassDraw.shapeMap.xy + glassDraw.shapeMap.zw;
    let field = textureSampleLevel(shape, shapeSampler, clamp(shapeUV, glassDraw.shapeClamp.xy, glassDraw.shapeClamp.zw), 0.0);
    return shadeGlassForeground(glassSourcePoint(p), field, glassInsideQuad(p), glassDraw.edrScale);
}

@fragment
fn glassForegroundSDFFragment(@builtin(position) position: vec4f) -> @location(0) vec4f {
    let p = position.xy;
    let sdfPoint = glassSDFPoint(p);
    let part = glassPartRegion(sdfPoint);
    let field = glassElement(sdfPoint, part.useBox, part.perCorner);
    return shadeGlassForeground(glassSourcePoint(p), field, part.visible, glassDraw.edrScale);
}
