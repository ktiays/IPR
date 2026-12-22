//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//


struct CornerMaskParameters {
    // Destination pixels to clip space.
    projection: vec4f,
    blend: vec2f,
    // 0: circular, nonzero: continuous.
    continuous: u32,
    // When nonzero, clamps corner coordinates to [-1, 0] before evaluating coverage.
    clampsCoordinates: u32,
}

// One saved region: its clip-space bounds in the saved atlas and its texel offset from destination.
struct SavedRegion {
    clipRect: vec4f,
    offset: vec2i,
    padding: vec2i,
}

// MARK: Save

@group(0) @binding(0) var destination: texture_2d<f32>;
@group(0) @binding(1) var<storage, read> regions: array<SavedRegion>;

struct SaveOut {
    @builtin(position) position: vec4f,
    @location(0) @interpolate(flat) region: u32,
}

// One instanced quad per saved corner region in the atlas.
@vertex
fn cornerMaskSaveVertex(@builtin(vertex_index) index: u32, @builtin(instance_index) region: u32) -> SaveOut {
    let corner = vec2f(f32(index & 1u), f32((index >> 1u) & 1u));
    let rect = regions[region].clipRect;
    var out: SaveOut;
    out.position = vec4f(mix(rect.xy, rect.zw, corner), 0.0, 1.0);
    out.region = region;
    return out;
}

// `cornerMaskSaveFragment`: each texel of the region's part of the saved copy takes the destination
// texel it covers.
@fragment
fn cornerMaskSaveFragment(in: SaveOut) -> @location(0) vec4f {
    return textureLoad(destination, vec2i(in.position.xy) - regions[in.region].offset, 0);
}

// MARK: Restore

// The restore's own bindings, distinct from the save's in this module.
@group(0) @binding(2) var saved: texture_2d<f32>;
@group(0) @binding(3) var<storage, read> parameters: CornerMaskParameters;

// `rendering::CornerMaskVertex`.
struct CornerMaskVertex {
    @location(0) position: vec2f,
    @location(1) coordinate: vec2f,
    @location(2) savedCoordinate: vec2f,
}

struct CornerMaskOut {
    @builtin(position) position: vec4f,
    @location(0) coordinate: vec2f,
    @location(1) savedCoordinate: vec2f,
}

// Transforms destination pixel coordinates to clip space.
@vertex
fn cornerMaskVertex(vertex: CornerMaskVertex) -> CornerMaskOut {
    var out: CornerMaskOut;
    out.position = vec4f(vertex.position * parameters.projection.xy + parameters.projection.zw, 0.0, 1.0);
    out.coordinate = vertex.coordinate;
    out.savedCoordinate = vertex.savedCoordinate;
    return out;
}

fn cornerImageCoverage(coordinate: vec2f) -> f32 {
    let uv = select(coordinate, clamp(coordinate, vec2f(-1.0), vec2f(0.0)), parameters.clampsCoordinates != 0u);
    let circle = circleImageCoverage(uv);
    let continuous = supercircleImageCoverage(uv, parameters.blend);
    return select(circle, continuous, parameters.continuous != 0u);
}

// The saved copy at a pixel coordinate: nearest, clamped to its edge.
fn savedTexel(coordinate: vec2f) -> vec4f {
    let size = vec2i(textureDimensions(saved));
    return textureLoad(saved, clamp(vec2i(floor(coordinate)), vec2i(0), size - 1), 0);
}

// First draw: the destination times the corner image's coverage, which the blend takes as the source alpha.
@fragment
fn cornerMaskMultiplyFragment(in: CornerMaskOut) -> @location(0) vec4f {
    return vec4f(cornerImageCoverage(in.coordinate));
}

// Second draw: the saved copy times the corner image's inverse, added to the destination.
@fragment
fn cornerMaskAddFragment(in: CornerMaskOut) -> @location(0) vec4f {
    let coverage = cornerImageCoverage(in.coordinate);
    return savedTexel(in.savedCoordinate) * (1.0 - coverage);
}
