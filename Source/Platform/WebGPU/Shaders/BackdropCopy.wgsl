//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//


// Metal's `BackdropCopyUniforms`: the buffer's and the source's texture sizes and the downsample taps in
// source texels.
struct BackdropCopyUniforms {
    targetSize: vec2f,
    sourceSize: vec2f,
    offsets: array<vec4f, 4>,
    weights: vec4f,
}

@group(0) @binding(0) var source: texture_2d<f32>;
@group(0) @binding(1) var sourceSampler: sampler;
@group(0) @binding(2) var<storage, read> u: BackdropCopyUniforms;

struct BackdropCopyOut {
    @builtin(position) position: vec4f,
    @location(0) texcoord: vec2f,
}

@vertex
fn backdropCopyVertex(
    @location(0) position: vec2f,
    @location(1) texcoord: vec2f,
) -> BackdropCopyOut {
    let clip = position / u.targetSize * 2.0 - 1.0;
    var out: BackdropCopyOut;
    out.position = vec4f(clip.x, -clip.y, 0.0, 1.0);
    out.texcoord = texcoord / u.sourceSize;
    return out;
}

@fragment
fn backdropCopyFragment(in: BackdropCopyOut) -> @location(0) vec4f {
    return textureSampleLevel(source, sourceSampler, in.texcoord, 0.0);
}

@fragment
fn backdropDownsample4Fragment(in: BackdropCopyOut) -> @location(0) vec4f {
    let texel = 1.0 / u.sourceSize;
    var sum = vec4f(0.0);
    for (var index = 0; index < 4; index++) {
        sum = fma(textureSampleLevel(source, sourceSampler, in.texcoord + u.offsets[index].xy * texel, 0.0), vec4f(u.weights[index]), sum);
    }
    return sum;
}

// Sixteen-tap downsample: the four offsets, then each with y negated, then with x negated, then with
// both.
@fragment
fn backdropDownsample8Fragment(in: BackdropCopyOut) -> @location(0) vec4f {
    let texel = 1.0 / u.sourceSize;
    let signs = array<vec2f, 4>(vec2f(1.0, 1.0), vec2f(1.0, -1.0), vec2f(-1.0, 1.0), vec2f(-1.0, -1.0));
    var sum = vec4f(0.0);
    for (var sign = 0; sign < 4; sign++) {
        for (var index = 0; index < 4; index++) {
            let offset = u.offsets[index].xy * signs[sign];
            sum = fma(textureSampleLevel(source, sourceSampler, in.texcoord + offset * texel, 0.0), vec4f(1.0 / 16.0), sum);
        }
    }
    return sum;
}
