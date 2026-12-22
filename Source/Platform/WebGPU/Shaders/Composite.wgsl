//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// The composite draw (`rendering::CompositeRun`), ported from the Metal backend: `compositeVertex` and
// the composite fragments of Metal/Shaders/Shaders.metal and the coverage of CompositeCoverage.h. The
// arithmetic and its order are Metal's. Assembled after RoundedClipCoverage.wgsl, which binds the
// instances' clips at group 0, binding 0.

// rendering::CompositeVariant, chosen per pipeline through the `variant` override.
const kCompositePlain: u32 = 0u;
const kCompositeEdgeAntialiased: u32 = 1u;
const kCompositeCircularClip: u32 = 2u;
const kCompositeContinuousClip: u32 = 3u;
const kCompositeGeneral: u32 = 4u;

override variant: u32 = kCompositeGeneral;
// A solid fill reads its premultiplied color from `atlasRect` and samples nothing.
override solid: bool = false;

// One instance (`webgpu::CompositeInstanceData`, Metal's `shader::InstanceData`); all rects are
// (minX, minY, maxX, maxY).
struct Instance {
    // Normalized UV rect mapped onto the whole quad; a solid fill's premultiplied color instead.
    @location(0) atlasRect: vec4f,
    // Normalized UV rect of the initialized source region.
    @location(1) sampleRect: vec4f,
    // Clip-space rect of the whole quad (left, top, right, bottom).
    @location(2) positionRect: vec4f,
    // The part of the quad this instance rasterizes.
    @location(3) pieceRect: vec4f,
    // The whole quad's origin in target pixels and the reciprocal of its pixel size.
    @location(4) pixelMap: vec4f,
    // Distances in points from the quad's edges to the antialiased content edges; negative for none.
    @location(5) edgeCoverage: vec4f,
    // The draw color's red, green and blue over its alpha.
    @location(6) tint: vec4f,
    @location(7) localSize: vec2f,
    @location(8) opacity: f32,
    @location(9) clipOffset: u32,
    @location(10) clipCount: u32,
}

struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) @interpolate(flat) atlasRect: vec4f,
    @location(1) @interpolate(flat) sampleRect: vec4f,
    @location(2) @interpolate(flat) pixelMap: vec4f,
    @location(3) @interpolate(flat) edgeCoverage: vec4f,
    @location(4) @interpolate(flat) tint: vec4f,
    @location(5) @interpolate(flat) localSize: vec2f,
    @location(6) @interpolate(flat) opacity: f32,
    @location(7) @interpolate(flat) clipOffset: u32,
    @location(8) @interpolate(flat) clipCount: u32,
}

@group(1) @binding(0) var sourceTexture: texture_2d<f32>;
@group(1) @binding(1) var sourceSampler: sampler;

// A four-vertex triangle strip over the unit square; the corner selects the piece's edges.
@vertex
fn compositeVertex(@builtin(vertex_index) index: u32, instance: Instance) -> VertexOut {
    let corner = vec2f(f32(index & 1u), f32((index >> 1u) & 1u));
    // A corner takes the piece's edge values themselves, so pieces of a split quad that meet compute
    // the same coordinate for their shared edge.
    let t = select(instance.pieceRect.xy, instance.pieceRect.zw, corner > vec2f(0.5));
    var out: VertexOut;
    out.position = vec4f(mix(instance.positionRect.xy, instance.positionRect.zw, t), 0.0, 1.0);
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

// CompositeCoverage.h `edgeAntialiasingCoverage`: the fraction of the pixel around `p` inside the
// content rectangle on its antialiased edges.
fn edgeAntialiasingCoverage(p: vec2f, size: vec2f, edges: vec4f, footprint: vec2f) -> f32 {
    let extent = 0.5 * max(footprint, vec2f(1e-6));
    let low = p - extent;
    let high = p + extent;
    let infinity = 3.402823466e38;
    let minEdge = vec2f(select(-infinity, edges.x, edges.x >= 0.0), select(-infinity, edges.y, edges.y >= 0.0));
    let maxEdge = vec2f(select(infinity, size.x - edges.z, edges.z >= 0.0), select(infinity, size.y - edges.w, edges.w >= 0.0));
    let covered = saturate((min(high, maxEdge) - max(low, minEdge)) / (2.0 * extent));
    return covered.x * covered.y;
}

// The draw color, premultiplied: (tint × opacity, opacity).
fn drawColor(in: VertexOut) -> vec4f {
    return vec4f(in.tint.rgb * in.opacity, in.opacity);
}

fn compositeCoverage(in: VertexOut, t: vec2f) -> f32 {
    let local = t * in.localSize;
    var coverage = 1.0;
    if (variant == kCompositeCircularClip) {
        coverage = roundedClipTerm(local, clips[in.clipOffset], false);
    } else if (variant == kCompositeContinuousClip) {
        coverage = roundedClipTerm(local, clips[in.clipOffset], true);
    } else if (variant == kCompositeGeneral) {
        let footprint = fwidth(local);
        coverage = roundedClipCoverage(local, in.clipOffset, in.clipCount);
        if (any(in.edgeCoverage >= vec4f(0.0))) {
            coverage *= edgeAntialiasingCoverage(local, in.localSize, in.edgeCoverage, footprint);
        }
    } else if (variant == kCompositeEdgeAntialiased) {
        coverage = edgeAntialiasingCoverage(local, in.localSize, in.edgeCoverage, fwidth(local));
    }
    return coverage;
}

// One composite fragment. The position in the whole quad comes from the fragment's pixel center and
// the quad's flat pixel map, so a piece of a split quad shades each pixel with the whole quad's values.
@fragment
fn compositeFragment(in: VertexOut) -> @location(0) vec4f {
    let t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    // `solid` is a pipeline constant, so the sample stays in uniform control flow.
    var color: vec4f;
    if (solid) {
        color = in.atlasRect;
    } else {
        let textureSize = vec2f(textureDimensions(sourceTexture));
        let uv = clampUVToSampleRect(mix(in.atlasRect.xy, in.atlasRect.zw, t), in.sampleRect, textureSize);
        color = textureSample(sourceTexture, sourceSampler, uv);
    }
    if (variant == kCompositePlain) {
        return color * drawColor(in);
    }
    return color * (drawColor(in) * compositeCoverage(in, t));
}
