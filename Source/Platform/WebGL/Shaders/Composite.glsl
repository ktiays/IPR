//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// The composite draw (`rendering::CompositeRun`, Composite.wgsl) with its arithmetic and order. Assembled
// after Common.glsl, RoundedClipCoverage.glsl and Sampling.glsl. The vertex stage reads one instance
// (`webgl::CompositeInstanceData`) from instance-stepped attributes; the fragment stage defines the
// coverage the extended composites share, and the base composite's `main` when `IPR_COMPOSITE_MAIN` is
// defined. `IPR_VARIANT` and `IPR_SOLID` are WGSL's `variant` and `solid` overrides.

#ifndef IPR_VARIANT
    #define IPR_VARIANT 4u
#endif
#ifndef IPR_SOLID
    #define IPR_SOLID 0
#endif

// rendering::CompositeVariant.
const uint kCompositePlain = 0u;
const uint kCompositeEdgeAntialiased = 1u;
const uint kCompositeCircularClip = 2u;
const uint kCompositeContinuousClip = 3u;
const uint kCompositeGeneral = 4u;

#ifdef IPR_VERTEX

// One instance; all rects are (minX, minY, maxX, maxY).
layout(location = 0) in vec4 inAtlasRect;
layout(location = 1) in vec4 inSampleRect;
layout(location = 2) in vec4 inPositionRect;
layout(location = 3) in vec4 inPieceRect;
layout(location = 4) in vec4 inPixelMap;
layout(location = 5) in vec4 inEdgeCoverage;
layout(location = 6) in vec4 inTint;
layout(location = 7) in vec2 inLocalSize;
layout(location = 8) in float inOpacity;
layout(location = 9) in uint inClipOffset;
layout(location = 10) in uint inClipCount;

flat out vec4 vAtlasRect;
flat out vec4 vSampleRect;
flat out vec4 vPixelMap;
flat out vec4 vEdgeCoverage;
flat out vec4 vTint;
flat out vec2 vLocalSize;
flat out float vOpacity;
flat out uint vClipOffset;
flat out uint vClipCount;

// The instance's flat values, for every vertex shader of the family.
void passInstance() {
    vAtlasRect = inAtlasRect;
    vSampleRect = inSampleRect;
    vPixelMap = inPixelMap;
    vEdgeCoverage = inEdgeCoverage;
    vTint = inTint;
    vLocalSize = inLocalSize;
    vOpacity = inOpacity;
    vClipOffset = inClipOffset;
    vClipCount = inClipCount;
}

#ifndef IPR_CUSTOM_VERTEX
// A four-vertex triangle strip over the unit square; the corner selects the piece's edges, so pieces of a
// split quad that meet compute the same coordinate for their shared edge.
void main() {
    vec2 corner = stripCorner(gl_VertexID);
    vec2 t = vec2((corner.x > 0.5) ? inPieceRect.z : inPieceRect.x, (corner.y > 0.5) ? inPieceRect.w : inPieceRect.y);
    gl_Position = iprPosition(vec4(mix(inPositionRect.xy, inPositionRect.zw, t), 0.0, 1.0));
    passInstance();
}
#endif

#endif

#ifdef IPR_FRAGMENT

flat in vec4 vAtlasRect;
flat in vec4 vSampleRect;
flat in vec4 vPixelMap;
flat in vec4 vEdgeCoverage;
flat in vec4 vTint;
flat in vec2 vLocalSize;
flat in float vOpacity;
flat in uint vClipOffset;
flat in uint vClipCount;

uniform sampler2D sourceTexture;

layout(location = 0) out vec4 fragColor;

// CompositeCoverage.h `edgeAntialiasingCoverage`: the fraction of the pixel around `p` inside the content
// rectangle on its antialiased edges.
float edgeAntialiasingCoverage(vec2 p, vec2 size, vec4 edges, vec2 footprint) {
    vec2 extent = 0.5 * max(footprint, vec2(1e-6));
    vec2 low = p - extent;
    vec2 high = p + extent;
    float infinity = 3.402823466e38;
    vec2 minEdge = vec2((edges.x >= 0.0) ? edges.x : -infinity, (edges.y >= 0.0) ? edges.y : -infinity);
    vec2 maxEdge = vec2((edges.z >= 0.0) ? (size.x - edges.z) : infinity, (edges.w >= 0.0) ? (size.y - edges.w) : infinity);
    vec2 covered = saturate((min(high, maxEdge) - max(low, minEdge)) / (2.0 * extent));
    return covered.x * covered.y;
}

// The draw color, premultiplied: (tint × opacity, opacity).
vec4 drawColor() {
    return vec4(vTint.rgb * vOpacity, vOpacity);
}

float compositeCoverageOf(vec2 t, vec2 localSize, vec4 edgeCoverage, uint clipOffset, uint clipCount) {
    vec2 local = t * localSize;
    float coverage = 1.0;
    if (IPR_VARIANT == kCompositeCircularClip) {
        coverage = roundedClipTerm(local, loadClip(clipOffset), false);
    } else if (IPR_VARIANT == kCompositeContinuousClip) {
        coverage = roundedClipTerm(local, loadClip(clipOffset), true);
    } else if (IPR_VARIANT == kCompositeGeneral) {
        vec2 footprint = fwidth(local);
        coverage = roundedClipCoverage(local, clipOffset, clipCount);
        if (any(greaterThanEqual(edgeCoverage, vec4(0.0)))) {
            coverage *= edgeAntialiasingCoverage(local, localSize, edgeCoverage, footprint);
        }
    } else if (IPR_VARIANT == kCompositeEdgeAntialiased) {
        coverage = edgeAntialiasingCoverage(local, localSize, edgeCoverage, fwidth(local));
    }
    return coverage;
}

float compositeCoverage(vec2 t) {
    return compositeCoverageOf(t, vLocalSize, vEdgeCoverage, vClipOffset, vClipCount);
}

// The position in the whole quad, from the fragment's pixel center and the quad's flat pixel map, so a
// piece of a split quad shades each pixel with the whole quad's values.
vec2 compositePosition() {
    return (gl_FragCoord.xy - vPixelMap.xy) * vPixelMap.zw;
}

#ifdef IPR_COMPOSITE_MAIN
void main() {
    vec2 t = compositePosition();
    vec4 color;
    #if IPR_SOLID
        color = vAtlasRect;
    #else
        vec2 size = vec2(textureSize(sourceTexture, 0));
        vec2 uv = clampUVToSampleRect(mix(vAtlasRect.xy, vAtlasRect.zw, t), vSampleRect, size);
        color = texture(sourceTexture, uv);
    #endif
    if (IPR_VARIANT == kCompositePlain) {
        fragColor = color * drawColor();
        return;
    }
    fragColor = color * (drawColor() * compositeCoverage(t));
}
#endif

#endif
