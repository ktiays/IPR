//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Layer shadows drawn in their destination's composite pass.
// Assembled after RoundedClipCoverage.wgsl, Sampling.wgsl, Composite.wgsl, and AnalyticImage.wgsl.

const kShadowSolid: u32 = 0u;
const kShadowPath: u32 = 1u;
const kShadowRectangle: u32 = 2u;
const kShadowRounded: u32 = 3u;

const kShadowSourceNone: u32 = 0u;
const kShadowSourceRectangle: u32 = 1u;
const kShadowSourceCircular: u32 = 2u;

struct ShadowParameters {
    color: vec4f,
    coefficients: array<vec4f, 2>,
    sourceRect: vec4f,
    kind: u32,
    inverted: u32,
    punchout: u32,
    sourceKind: u32,
    sourceParameters: vec4f,
    meshTransform: vec4f,
}

@group(1) @binding(2) var shadowSource: texture_2d<f32>;
@group(1) @binding(3) var gaussianSampler: sampler;
@group(1) @binding(4) var<storage, read> shadow: ShadowParameters;

// Rational approximation to erfc(x) (Abramowitz & Stegun 7.1.26).
fn shadowComplementaryErrorApprox(x: f32) -> f32 {
    let ax = abs(x);
    let t = 1.0 / (1.0 + 0.3275911 * ax);
    let poly =
        ((((1.061405429 * t - 1.453152027) * t + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t;
    let tail = poly * exp(-ax * ax);
    return select(2.0 - tail, tail, x >= 0.0);
}

// Normalized Gaussian CDF falloff over z in [-2, 2]: 1 at z <= -2, 0.5 at z = 0, and 0 at z >= 2.
fn shadowGaussianFalloff(z: f32) -> f32 {
    let clamped = clamp(z, -2.0, 2.0);
    let erfMag = 1.0 - shadowComplementaryErrorApprox(abs(clamped));
    let signedErf = select(-erfMag, erfMag, clamped >= 0.0);
    return saturate(0.5 - 0.5023498 * signedErf);
}

fn roundedShadowCoverage(coordinate: vec2f) -> f32 {
    let radius = length(coordinate);
    let t = saturate(min(coordinate.x, coordinate.y) / max(coordinate.x, coordinate.y));
    let a = shadow.coefficients[0];
    let b = shadow.coefficients[1];
    let polynomial = (((a.x * t + a.y) * t + a.z) * t + a.w) * t + b.x;
    let smoothStepWeight = t * t * (3.0 - 2.0 * t);
    let signedOffset = (radius - 1.0 - radius * (t * t) * polynomial) * (b.y + smoothStepWeight * b.z);
    return shadowGaussianFalloff(signedOffset);
}

fn shadowSourceCoverage(uv: vec2f) -> f32 {
    if (shadow.sourceKind == kShadowSourceRectangle) {
        let coverage = saturate((1.0 - abs(uv)) / max(fwidth(uv), vec2f(1e-4)) + 0.5);
        return coverage.x * coverage.y;
    }
    if (shadow.sourceKind == kShadowSourceCircular) {
        return circleImageCoverage(uv);
    }
    return supercircleImageCoverage(uv, shadow.sourceParameters.xy);
}

fn gaussianLookup(uv: vec2f) -> f32 {
    return textureSampleLevel(sourceTexture, gaussianSampler, uv, 0.0).r;
}

@fragment
fn layerShadowCompositeFragment(in: VertexOut) -> @location(0) vec4f {
    let t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    let uv = mix(in.atlasRect.xy, in.atlasRect.zw, t);
    let coverage = compositeCoverage(in, t);
    let rectangle = gaussianLookup(uv);
    let path = textureSample(sourceTexture, sourceSampler, uv).r;
    let sourceUV = mix(shadow.sourceRect.xy, shadow.sourceRect.zw, t);
    let sourceMask = textureSample(shadowSource, sourceSampler, sourceUV).r;
    var mask = 1.0;
    if (shadow.kind == kShadowRectangle) {
        mask = rectangle;
    } else if (shadow.kind == kShadowRounded) {
        mask = roundedShadowCoverage(uv);
    } else if (shadow.kind == kShadowPath) {
        mask = path;
    }
    if (shadow.inverted != 0u) {
        mask = 1.0 - mask;
    }
    var color = shadow.color * in.opacity * mask;
    if (shadow.punchout != 0u) {
        let original = select(shadowSourceCoverage(sourceUV), sourceMask, shadow.sourceKind == kShadowSourceNone);
        color *= 1.0 - original;
    }
    return color * coverage;
}

struct MeshVertex {
    @location(11) position: vec2f,
    @location(12) primary: vec2f,
    @location(13) source: vec2f,
}

struct MeshOut {
    @builtin(position) position: vec4f,
    @location(0) primary: vec2f,
    @location(1) source: vec2f,
    @location(2) @interpolate(flat) edgeCoverage: vec4f,
    @location(3) @interpolate(flat) pixelMap: vec4f,
    @location(4) @interpolate(flat) localSize: vec2f,
    @location(5) @interpolate(flat) opacity: f32,
    @location(6) @interpolate(flat) clipOffset: u32,
    @location(7) @interpolate(flat) clipCount: u32,
}

@vertex
fn layerShadowMeshVertex(vertex: MeshVertex, instance: Instance) -> MeshOut {
    var out: MeshOut;
    out.position = vec4f(vertex.position * shadow.meshTransform.xy + shadow.meshTransform.zw, 0.0, 1.0);
    out.primary = vertex.primary;
    out.source = vertex.source;
    out.edgeCoverage = instance.edgeCoverage;
    out.pixelMap = instance.pixelMap;
    out.localSize = instance.localSize;
    out.opacity = instance.opacity;
    out.clipOffset = instance.clipOffset;
    out.clipCount = instance.clipCount;
    return out;
}

@fragment
fn layerShadowMeshCompositeFragment(in: MeshOut) -> @location(0) vec4f {
    var clipInput: VertexOut;
    clipInput.position = in.position;
    clipInput.pixelMap = in.pixelMap;
    clipInput.edgeCoverage = in.edgeCoverage;
    clipInput.localSize = in.localSize;
    clipInput.opacity = 1.0;
    clipInput.clipOffset = in.clipOffset;
    clipInput.clipCount = in.clipCount;
    let t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    let coverage = compositeCoverage(clipInput, t);
    let rectangle = gaussianLookup(in.primary);
    var primary = rectangle;
    if (shadow.kind != kShadowRectangle) {
        primary = roundedShadowCoverage(in.primary);
    }
    let source = shadowSourceCoverage(in.source);
    let color = shadow.color * in.opacity * primary * (1.0 - source);
    return color * coverage;
}
