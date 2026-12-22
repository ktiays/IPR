//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// 9-tap separable binomial [1/4, 1/2, 1/4] (x) [1/4, 1/2, 1/4] Gaussian mip pyramid
// and continuous-LOD variable blur composition.

struct InputRegion {
    atlasRect: vec4f,
    sampleRect: vec4f,
    frameMin: vec2f,
    frameMax: vec2f,
}

fn inputLocal(region: InputRegion, position: vec2f) -> vec2f {
    return (position - region.frameMin) / (region.frameMax - region.frameMin);
}

fn inputUV(region: InputRegion, local: vec2f, textureSize: vec2f) -> vec2f {
    return clampUVToSampleRect(mix(region.atlasRect.xy, region.atlasRect.zw, local), region.sampleRect, textureSize);
}

// MARK: - Pyramid generation

@group(0) @binding(0) var chainInput: texture_2d<f32>;
@group(0) @binding(1) var chainLevel: texture_storage_2d<CHAIN_FORMAT, write>;
@group(0) @binding(2) var chainSampler: sampler;

struct CopyUniforms {
    input: InputRegion,
    origin: vec2f,
    width: u32,
    height: u32,
}

struct MirrorCopyUniforms {
    input: InputRegion,
    origin: vec2f,
    clampMin: vec2f,
    clampMax: vec2f,
    width: u32,
    height: u32,
    skipsBaseLevel: i32,
}

struct DownsampleUniforms {
    texel: vec2f,
    width: u32,
    height: u32,
}

@group(0) @binding(3) var<storage, read> copyUniforms: CopyUniforms;
@group(0) @binding(4) var<storage, read> mirrorUniforms: MirrorCopyUniforms;
@group(0) @binding(5) var<storage, read> downsampleUniforms: DownsampleUniforms;

@compute @workgroup_size(16, 16)
fn variableBlurCopyKernel(@builtin(global_invocation_id) gid: vec3u) {
    let u = copyUniforms;
    if (gid.x >= u.width || gid.y >= u.height) {
        return;
    }
    let pixel = vec2f(gid.xy) + 0.5 - u.origin;
    let local = inputLocal(u.input, pixel);
    var value = vec4f(0.0);
    if (all(local >= vec2f(0.0)) && all(local < vec2f(1.0))) {
        let size = vec2f(textureDimensions(chainInput));
        value = textureSampleLevel(chainInput, chainSampler, inputUV(u.input, local, size), 0.0);
    }
    textureStore(chainLevel, gid.xy, value);
}

fn sampleMirroredTexel(index: vec2f, size: vec2f) -> vec4f {
    let u = mirrorUniforms;
    var pixel = index - u.origin;
    pixel = select(pixel, 2.0 * u.clampMin - pixel, pixel < u.clampMin);
    pixel = select(pixel, 2.0 * u.clampMax - pixel, pixel > u.clampMax);
    pixel = clamp(pixel, u.clampMin, u.clampMax);
    let local = inputLocal(u.input, pixel + 0.5);
    return textureSampleLevel(chainInput, chainSampler, inputUV(u.input, local, size), 0.0);
}

fn sampleMirroredBox2x2(index: vec2f, size: vec2f, unitTexelStep: bool) -> vec4f {
    let u = mirrorUniforms;
    let p0 = index - u.origin;
    if (unitTexelStep && all(p0 >= u.clampMin) && all(p0 + vec2f(1.0) <= u.clampMax)) {
        let local = inputLocal(u.input, p0 + vec2f(1.0));
        return textureSampleLevel(chainInput, chainSampler, inputUV(u.input, local, size), 0.0);
    }
    return 0.25 * (
        sampleMirroredTexel(index, size) +
        sampleMirroredTexel(index + vec2f(1.0, 0.0), size) +
        sampleMirroredTexel(index + vec2f(0.0, 1.0), size) +
        sampleMirroredTexel(index + vec2f(1.0, 1.0), size)
    );
}

fn combineBinomial3x3(center: vec4f, cardinalSum: vec4f, diagonalSum: vec4f) -> vec4f {
    return center * 0.25 + cardinalSum * 0.125 + diagonalSum * 0.0625;
}

@compute @workgroup_size(16, 16)
fn variableBlurMirrorCopyKernel(@builtin(global_invocation_id) gid: vec3u) {
    let u = mirrorUniforms;
    if (gid.x >= u.width || gid.y >= u.height) {
        return;
    }
    let size = vec2f(textureDimensions(chainInput));
    if (u.skipsBaseLevel == 0) {
        textureStore(chainLevel, gid.xy, sampleMirroredTexel(vec2f(gid.xy), size));
        return;
    }
    let frameExtent = u.input.frameMax - u.input.frameMin;
    let texelExtent = (u.input.atlasRect.zw - u.input.atlasRect.xy) * size;
    let texelOrigin = u.input.atlasRect.xy * size - u.input.frameMin - u.origin;
    let unitTexelStep = all(abs(texelExtent - frameExtent) < vec2f(1e-3)) &&
        all(abs(texelOrigin - round(texelOrigin)) < vec2f(1e-3));
    let base = 2.0 * vec2f(gid.xy);
    let center = sampleMirroredBox2x2(base, size, unitTexelStep);
    let cardinalSum = sampleMirroredBox2x2(base + vec2f(-2.0, 0.0), size, unitTexelStep) +
        sampleMirroredBox2x2(base + vec2f(2.0, 0.0), size, unitTexelStep) +
        sampleMirroredBox2x2(base + vec2f(0.0, -2.0), size, unitTexelStep) +
        sampleMirroredBox2x2(base + vec2f(0.0, 2.0), size, unitTexelStep);
    let diagonalSum = sampleMirroredBox2x2(base + vec2f(-2.0, -2.0), size, unitTexelStep) +
        sampleMirroredBox2x2(base + vec2f(-2.0, 2.0), size, unitTexelStep) +
        sampleMirroredBox2x2(base + vec2f(2.0, -2.0), size, unitTexelStep) +
        sampleMirroredBox2x2(base + vec2f(2.0, 2.0), size, unitTexelStep);
    textureStore(chainLevel, gid.xy, combineBinomial3x3(center, cardinalSum, diagonalSum));
}

@compute @workgroup_size(16, 16)
fn variableBlurDownsampleKernel(@builtin(global_invocation_id) gid: vec3u) {
    let u = downsampleUniforms;
    if (gid.x >= u.width || gid.y >= u.height) {
        return;
    }
    let centerUV = (vec2f(gid.xy) + 0.5) * u.texel;
    let stepX = vec2f(u.texel.x, 0.0);
    let stepY = vec2f(0.0, u.texel.y);
    let center = textureSampleLevel(chainInput, chainSampler, centerUV, 0.0);
    let cardinalSum = textureSampleLevel(chainInput, chainSampler, centerUV - stepX, 0.0) +
        textureSampleLevel(chainInput, chainSampler, centerUV + stepX, 0.0) +
        textureSampleLevel(chainInput, chainSampler, centerUV - stepY, 0.0) +
        textureSampleLevel(chainInput, chainSampler, centerUV + stepY, 0.0);
    let diagonalSum = textureSampleLevel(chainInput, chainSampler, centerUV - stepX - stepY, 0.0) +
        textureSampleLevel(chainInput, chainSampler, centerUV - stepX + stepY, 0.0) +
        textureSampleLevel(chainInput, chainSampler, centerUV + stepX - stepY, 0.0) +
        textureSampleLevel(chainInput, chainSampler, centerUV + stepX + stepY, 0.0);
    textureStore(chainLevel, gid.xy, combineBinomial3x3(center, cardinalSum, diagonalSum));
}

// MARK: - Composition pass

struct VariableBlurUniforms {
    maskAtlasRect: vec4f,
    maskSampleRect: vec4f,
    maskFrameMin: vec2f,
    maskFrameMax: vec2f,
    fillMaskAtlasRect: vec4f,
    fillMaskSampleRect: vec4f,
    fillMaskFrameMin: vec2f,
    fillMaskFrameMax: vec2f,
    inputFrameMin: vec2f,
    inputFrameMax: vec2f,
    chainOrigin: vec2f,
    chainSize: vec2f,
    tap: vec2f,
    drawableSize: vec2f,
    maxBlur: f32,
    fillRadius: f32,
    darkenOpacity: f32,
    lightenOpacity: f32,
    normalOpacity: f32,
    hasMask: i32,
    hasFillMask: i32,
    drawsFill: i32,
    normalizesEdges: i32,
    fade: i32,
}

@group(0) @binding(6) var chain: texture_2d<f32>;
@group(0) @binding(7) var mask: texture_2d<f32>;
@group(0) @binding(8) var fillMask: texture_2d<f32>;
@group(0) @binding(9) var drawSampler: sampler;
@group(0) @binding(10) var<storage, read> u: VariableBlurUniforms;

@vertex
fn variableBlurVertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
    let corner = vec2f(f32(index & 1u), f32((index >> 1u) & 1u));
    return vec4f(corner * 2.0 - 1.0, 0.0, 1.0);
}

fn evaluateMaskCoverage(
    coverage: texture_2d<f32>,
    pixel: vec2f,
    atlasRect: vec4f,
    sampleRect: vec4f,
    frameMin: vec2f,
    frameMax: vec2f,
    enabled: bool
) -> f32 {
    if (!enabled) {
        return 1.0;
    }
    if (any(frameMax <= frameMin)) {
        return 0.0;
    }
    let local = (pixel - frameMin) / (frameMax - frameMin);
    if (any(local < vec2f(0.0)) || any(local >= vec2f(1.0))) {
        return 0.0;
    }
    let size = vec2f(textureDimensions(coverage));
    let uv = mix(atlasRect.xy, atlasRect.zw, local);
    return saturate(textureSampleLevel(coverage, drawSampler, clampUVToSampleRect(uv, sampleRect, size), 0.0).a);
}

fn blurSigmaToLod(sigma: f32) -> f32 {
    if (sigma <= 0.0) {
        return 0.0;
    }
    return 0.5 * log2(1.0 + (12.0 / 11.0) * sigma * sigma);
}

@fragment
fn variableBlurFragment(@builtin(position) position: vec4f) -> @location(0) vec4f {
    let pixel = position.xy;
    if (any(pixel < u.inputFrameMin) || any(pixel >= u.inputFrameMax)) {
        return vec4f(0.0);
    }
    let amount = evaluateMaskCoverage(
        mask,
        pixel,
        u.maskAtlasRect,
        u.maskSampleRect,
        u.maskFrameMin,
        u.maskFrameMax,
        u.hasMask != 0
    );
    let sigma = u.maxBlur * amount;
    let lod = blurSigmaToLod(sigma);
    let uv = (pixel + u.chainOrigin) / u.chainSize;
    var blur = textureSampleLevel(chain, drawSampler, uv, lod);
    if (u.normalizesEdges != 0) {
        blur = vec4f(blur.rgb / max(0.001, blur.a), 1.0);
    }
    if (u.drawsFill != 0) {
        let fillLod = blurSigmaToLod(u.fillRadius);
        let fillSample = textureSampleLevel(chain, drawSampler, uv, fillLod);
        let fillColor = fillSample.rgb / max(fillSample.a, 1e-6);
        let baseColor = blur.rgb / max(blur.a, 1e-6);
        let fillWeight = evaluateMaskCoverage(
            fillMask,
            pixel,
            u.fillMaskAtlasRect,
            u.fillMaskSampleRect,
            u.fillMaskFrameMin,
            u.fillMaskFrameMax,
            u.hasFillMask != 0
        );
        let darken = fillWeight * u.darkenOpacity;
        let lighten = fillWeight * u.lightenOpacity;
        var blended = darken * min(baseColor, fillColor) +
            lighten * max(baseColor, fillColor) +
            (1.0 - darken - lighten) * baseColor;
        blended = mix(blended, fillColor, fillWeight * u.normalOpacity);
        blur = vec4f(blended * blur.a, blur.a);
    }
    if (u.fade != 0) {
        blur *= smoothstep(0.0, 0.25, sigma);
    }
    return blur;
}
