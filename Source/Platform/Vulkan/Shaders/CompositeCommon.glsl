//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Shared composite coverage helpers (`Shaders/Composite.wgsl`).
// Requires `Common.glsl` and `RoundedClipCoverage.glsl`.

const uint kCompositePlain = 0u;
const uint kCompositeEdgeAntialiased = 1u;
const uint kCompositeCircularClip = 2u;
const uint kCompositeContinuousClip = 3u;
const uint kCompositeGeneral = 4u;

float edgeAntialiasingCoverage(vec2 p, vec2 size, vec4 edges, vec2 footprint) {
    vec2 extent = 0.5 * max(footprint, vec2(1e-6));
    vec2 low = p - extent;
    vec2 high = p + extent;
    float infinity = 3.402823466e38;
    vec2 minEdge = vec2(
        (edges.x >= 0.0) ? edges.x : -infinity,
        (edges.y >= 0.0) ? edges.y : -infinity
    );
    vec2 maxEdge = vec2(
        (edges.z >= 0.0) ? (size.x - edges.z) : infinity,
        (edges.w >= 0.0) ? (size.y - edges.w) : infinity
    );
    vec2 covered = saturate((min(high, maxEdge) - max(low, minEdge)) / (2.0 * extent));
    return covered.x * covered.y;
}

vec4 compositeDrawColor(vec4 tint, float opacity) {
    return vec4(tint.rgb * opacity, opacity);
}

float evaluateCompositeCoverage(
    uint variantMode,
    vec2 t,
    vec2 localSize,
    vec4 edgeCoverage,
    uint clipOffset,
    uint clipCount
) {
    vec2 local = t * localSize;
    float coverage = 1.0;
    if (variantMode == kCompositeCircularClip) {
        coverage = roundedClipTerm(local, clips[clipOffset], false);
    } else if (variantMode == kCompositeContinuousClip) {
        coverage = roundedClipTerm(local, clips[clipOffset], true);
    } else if (variantMode == kCompositeGeneral) {
        vec2 footprint = fwidth(local);
        coverage = roundedClipCoverage(local, clipOffset, clipCount);
        if (any(greaterThanEqual(edgeCoverage, vec4(0.0)))) {
            coverage *= edgeAntialiasingCoverage(local, localSize, edgeCoverage, footprint);
        }
    } else if (variantMode == kCompositeEdgeAntialiased) {
        coverage = edgeAntialiasingCoverage(local, localSize, edgeCoverage, fwidth(local));
    }
    return coverage;
}
