//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// The projection draw (`rendering::ProjectionDraw`), ported from the Metal backend's
// `projectColorFragment` (Metal/Shaders/Shaders.metal): every pixel of the target is mapped back
// through the inverse homography into the source, sampled with the UV's own derivatives so a
// perspective keeps its level of detail, and covered by the source's rounded clips. Assembled after
// RoundedClipCoverage.wgsl, which binds the clips at group 0, binding 0.
//
// WGSL has no `isfinite`, and an implementation may assume no NaN or infinity arises, so finiteness is
// read from the exponent bits, which no such assumption removes.

// Metal's `shader::ProjectionUniforms`.
struct ProjectionParameters {
    roundedClipCount: u32,
    inverseX: vec4f,
    inverseY: vec4f,
    inverseW: vec4f,
    sourceFrame: vec4f,
    atlasRect: vec4f,
    sampleRect: vec4f,
    clipRect: vec4f,
    drawableSize: vec2f,
}

@group(1) @binding(0) var<storage, read> u: ProjectionParameters;
@group(1) @binding(1) var sourceTexture: texture_2d<f32>;
@group(1) @binding(2) var sourceSampler: sampler;

// A four-vertex triangle strip over the whole target.
@vertex
fn projectionVertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
    let corner = vec2f(f32(index & 1u), f32((index >> 1u) & 1u));
    return vec4f(corner * 2.0 - 1.0, 0.0, 1.0);
}

fn finite(value: f32) -> bool {
    return (bitcast<u32>(value) & 0x7f800000u) != 0x7f800000u;
}

fn finite2(value: vec2f) -> bool {
    return finite(value.x) && finite(value.y);
}

// Metal's `projectSample`: the source UV of pixel `p`, and whether `p` lies on the source.
fn projectSample(p: vec2f, uv: ptr<function, vec2f>) -> bool {
    let pixel = vec3f(p, 1.0);
    let w = dot(u.inverseW.xyz, pixel);
    let local = vec2f(dot(u.inverseX.xyz, pixel), dot(u.inverseY.xyz, pixel)) / w;
    *uv = mix(u.atlasRect.xy, u.atlasRect.zw, (local - u.sourceFrame.xy) / (u.sourceFrame.zw - u.sourceFrame.xy));
    // Color sampling evaluates derivatives outside coverage too; never send a NaN UV to it.
    if (!finite2(*uv)) {
        *uv = u.atlasRect.xy;
    }
    return w > 0.0 && w <= 1e6 && finite2(local) &&
        all(p < u.drawableSize) && all(p >= u.clipRect.xy) && all(p < u.clipRect.zw) &&
        all(local >= u.sourceFrame.xy) && all(local < u.sourceFrame.zw);
}

@fragment
fn projectColorFragment(@builtin(position) position: vec4f) -> @location(0) vec4f {
    var uv: vec2f;
    let valid = projectSample(position.xy, &uv);
    // Derivatives before divergent coverage; the UV's derivatives preserve the perspective's level of detail.
    let dx = dpdx(uv);
    let dy = dpdy(uv);
    uv = clampUVToSampleRect(uv, u.sampleRect, vec2f(textureDimensions(sourceTexture)));
    let value = textureSampleGrad(sourceTexture, sourceSampler, uv, dx, dy);
    let pixel = vec3f(position.xy, 1.0);
    let divisor = dot(u.inverseW.xyz, pixel);
    var local = vec2f(dot(u.inverseX.xyz, pixel), dot(u.inverseY.xyz, pixel)) / divisor - u.sourceFrame.xy;
    // Invalid projected neighbours must not inject NaNs into a valid pixel's derivatives.
    let extent = u.sourceFrame.zw - u.sourceFrame.xy;
    local = select(vec2f(0.0), clamp(local, -extent, 2.0 * extent), finite2(local));
    let coverage = roundedClipCoverage(local, 0u, u.roundedClipCount);
    return select(vec4f(0.0), value * coverage, valid);
}
