//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

struct BlurVertexUniforms {
    projection: vec4f,
    textureScale: vec2f,
    sourceTextureScale: vec2f,
}

struct BlurFragmentUniforms {
    offset: array<vec2f, 8>,
    weight: array<vec4f, 2>,
    color: vec4f,
    divide: f32,
    edrScale: f32,
    pairCount: i32,
    hasCenter: i32,
}

@group(0) @binding(0) var texture0: texture_2d<f32>;
@group(0) @binding(1) var texture1: texture_2d<f32>;
@group(0) @binding(2) var linearSampler: sampler;
@group(0) @binding(3) var nearestSampler: sampler;
@group(0) @binding(5) var<storage, read> vertexUniforms: BlurVertexUniforms;
@group(0) @binding(6) var<storage, read> u: BlurFragmentUniforms;

struct BlurPassOut {
    @builtin(position) position: vec4f,
    @location(0) texcoord0: vec2f,
    @location(1) texcoord1: vec2f,
}

@vertex
fn blurPassVertex(
    @location(0) position: vec2f,
    @location(1) texcoord: vec2f,
    @location(2) sourceTexcoord: vec2f,
) -> BlurPassOut {
    let p = vertexUniforms.projection;
    var out: BlurPassOut;
    out.position = vec4f(p.x * position.x + p.z, p.y * position.y + p.w, 0.0, 1.0);
    out.texcoord0 = vertexUniforms.textureScale * texcoord;
    out.texcoord1 = vertexUniforms.sourceTextureScale * sourceTexcoord;
    return out;
}

fn blurSample(texcoord: vec2f) -> vec4f {
    return textureSampleLevel(texture0, linearSampler, texcoord, 0.0);
}

fn blurSampleClamped(texcoord: vec2f, minUV: vec2f) -> vec4f {
    var color = textureSampleLevel(texture0, linearSampler, max(texcoord, minUV), 0.0);
    if ((u.hasCenter & 2) != 0) {
        let size = vec2f(textureDimensions(texture0));
        let p = texcoord * size;
        let fade = clamp(p + 0.5, vec2f(0.0), vec2f(1.0)) * clamp(size + 0.5 - p, vec2f(0.0), vec2f(1.0));
        color *= fade.x * fade.y;
    }
    return color;
}

fn kernelWeight(index: i32) -> f32 {
    return u.weight[index / 4][index % 4];
}

fn finishBlurColor(accumIn: vec4f, allowsNormalization: bool) -> vec4f {
    var accum = accumIn;
    if (allowsNormalization && u.divide != 0.0) {
        accum /= max(0.001, accum.a);
    }
    return vec4f(accum.rgb * u.edrScale, accum.a);
}

fn evaluateSeparableGaussian(center: vec2f, minUV: vec2f, pairCount: i32, includeCenter: bool) -> vec4f {
    var accum = vec4f(0.0);
    var weightIndex = 0;
    if (includeCenter) {
        accum = blurSampleClamped(center, minUV) * kernelWeight(0);
        weightIndex = 1;
    }
    for (var pair = 0; pair < pairCount; pair += 1) {
        let delta = u.offset[pair];
        let symmetricSum = blurSampleClamped(center - delta, minUV) + blurSampleClamped(center + delta, minUV);
        accum = fma(vec4f(kernelWeight(weightIndex + pair)), symmetricSum, accum);
    }
    return accum;
}

@fragment
fn blurSampleFragment(in: BlurPassOut) -> @location(0) vec4f {
    return blurSampleClamped(in.texcoord0, in.texcoord1);
}

@fragment
fn blurClearEdgeFragment(in: BlurPassOut) -> @location(0) vec4f {
    return vec4f(0.0);
}

@fragment
fn singlePassBlurFragment(in: BlurPassOut) -> @location(0) vec4f {
    var sum = vec4f(0.0);
    for (var index = 0; index < 4; index += 1) {
        sum += blurSampleClamped(in.texcoord0 + u.offset[index], in.texcoord1);
    }
    return finishBlurColor(sum * u.weight[0].x, true);
}

@fragment
fn blurDownsample4Fragment(in: BlurPassOut) -> @location(0) vec4f {
    var accum = vec4f(0.0);
    for (var index = 0; index < 4; index += 1) {
        accum = fma(blurSampleClamped(in.texcoord0 + u.offset[index], in.texcoord1), vec4f(kernelWeight(index)), accum);
    }
    return finishBlurColor(accum, false);
}

@fragment
fn blurDownsample8Fragment(in: BlurPassOut) -> @location(0) vec4f {
    let quadrantSigns = array<vec2f, 4>(vec2f(1.0, 1.0), vec2f(1.0, -1.0), vec2f(-1.0, 1.0), vec2f(-1.0, -1.0));
    var accum = vec4f(0.0);
    for (var quadrant = 0; quadrant < 4; quadrant += 1) {
        for (var index = 0; index < 4; index += 1) {
            let delta = quadrantSigns[quadrant] * u.offset[index];
            accum = fma(blurSampleClamped(in.texcoord0 + delta, in.texcoord1), vec4f(0.0625), accum);
        }
    }
    return finishBlurColor(accum, false);
}

@fragment
fn blurSeparableFragment(in: BlurPassOut) -> @location(0) vec4f {
    let pairs = clamp(u.pairCount, 0, 7);
    let includeCenter = (u.hasCenter & 1) != 0;
    return finishBlurColor(
        evaluateSeparableGaussian(in.texcoord0, in.texcoord1, pairs, includeCenter),
        !includeCenter
    );
}

@fragment
fn blurUnpremultipliedUpsampleFragment(in: BlurPassOut) -> @location(0) vec4f {
    let sampleColor = blurSample(in.texcoord0);
    return vec4f(sampleColor.rgb / max(sampleColor.a, 1e-6), 1.0);
}

@fragment
fn blurShadowUpsampleFragment(in: BlurPassOut) -> @location(0) vec4f {
    return u.color * blurSample(in.texcoord0).a;
}

@fragment
fn blurKeptSourceUpsampleFragment(in: BlurPassOut) -> @location(0) vec4f {
    let kept = textureSampleLevel(texture1, nearestSampler, in.texcoord1, 0.0).a;
    return u.color * blurSample(in.texcoord0).a * (1.0 - kept);
}

@fragment
fn blurFieldResolveFragment(in: BlurPassOut) -> @location(0) vec4f {
    let sampleColor = blurSample(in.texcoord0);
    if (sampleColor.a < 0.5) {
        discard;
    }
    let normal = normalize(vec2f(sampleColor.g, sampleColor.b));
    return vec4f(sampleColor.r / sampleColor.a, normal.x, normal.y, 1.0);
}

struct BlurInputRegion {
    atlasRect: vec4f,
    sampleRect: vec4f,
    frameMin: vec2f,
    frameMax: vec2f,
}

struct BlurSourceUniforms {
    input: BlurInputRegion,
    anchor: vec2i,
    targetOrigin: vec2i,
    targetSize: vec2i,
}

@group(0) @binding(7) var<storage, read> source: BlurSourceUniforms;

@vertex
fn blurSourceVertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
    let corner = vec2f(f32(index & 1u), f32((index >> 1u) & 1u));
    return vec4f(corner * 2.0 - 1.0, 0.0, 1.0);
}

@fragment
fn blurSourceFragment(@builtin(position) position: vec4f) -> @location(0) vec4f {
    let p = vec2i(floor(position.xy));
    if (any(p >= source.targetSize)) {
        return vec4f(0.0);
    }
    let region = source.input;
    let local = (vec2f(p + source.targetOrigin - source.anchor) + 0.5 - region.frameMin) / (region.frameMax - region.frameMin);
    if (any(local < vec2f(0.0)) || any(local >= vec2f(1.0))) {
        return vec4f(0.0);
    }
    let size = vec2f(textureDimensions(texture0));
    let uv = clampUVToSampleRect(mix(region.atlasRect.xy, region.atlasRect.zw, local), region.sampleRect, size);
    return textureSampleLevel(texture0, linearSampler, uv, 0.0);
}
