//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

//  Path field kernel: per-tile binning of prepared polygon edges, then per pixel the exact
//  pixel-area coverage of the fill and stroke sets composited stroke over fill.
//
//  Conventions (see PathValidity.h): polygons are valid, so the winding number is 0 or 1 on
//  every face. The rightward horizontal ray from `p` crosses edge (a, b) iff
//  (a.y <= p.y) != (b.y <= p.y) and the edge's x at p.y is > p.x; the crossing is signed by the
//  edge direction (+1 when b.y > a.y). Horizontal edges never cross. The interior lies to the left
//  of an upward edge, so the outward normal of an edge is (dy, -dx) normalised.
//

#include <metal_stdlib>
#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;

// MARK: - Segment helpers

static inline float4 segmentBox(PathSegment s) {
    return float4(min(s.a, s.b), max(s.a, s.b));
}

/// The x-range covered by the edge over its overlap with the y-interval [yLo, yHi], or an empty
/// range (min > max) when the edge does not cross that band. Exact for a segment: x is linear in y.
static inline float2 xRange(PathSegment s, float yLo, float yHi) {
    float ay = s.a.y;
    float by = s.b.y;
    float lo = max(min(ay, by), yLo);
    float hi = min(max(ay, by), yHi);
    if (hi < lo || (hi == lo && ay != by && (lo == max(ay, by) || hi == min(ay, by)) && hi != max(ay, by))) {
        return float2(INFINITY, -INFINITY);
    }
    if (ay == by) {
        // Horizontal: never crosses a ray; irrelevant to rows unless it lies inside the band.
        return (ay >= yLo && ay < yHi) ? float2(min(s.a.x, s.b.x), max(s.a.x, s.b.x)) : float2(INFINITY, -INFINITY);
    }
    if (hi <= lo) {
        return float2(INFINITY, -INFINITY);
    }
    float m = (s.b.x - s.a.x) / (by - ay);
    float x0 = s.a.x + (lo - ay) * m;
    float x1 = s.a.x + (hi - ay) * m;
    return float2(min(x0, x1), max(x0, x1));
}

/// Integral over y of clamp(x_e(y) - x0, 0, 1) across the edge's overlap with the pixel row
/// [y0, y0 + 1), signed by the edge direction. Summed over the edges of a valid set this is the
/// exact area of the set inside the pixel.
static inline float edgeAreaIn(PathSegment s, float2 pixelOrigin, float rangeLo, float rangeHi) {
    s.a -= pixelOrigin;
    s.b -= pixelOrigin;
    rangeLo -= pixelOrigin.y;
    rangeHi -= pixelOrigin.y;
    pixelOrigin = float2(0.0);
    float ay = s.a.y;
    float by = s.b.y;
    if (ay == by) {
        return 0.0;
    }
    float sign = by > ay ? 1.0 : -1.0;
    float yLo = max(max(min(ay, by), pixelOrigin.y), rangeLo);
    float yHi = min(min(max(ay, by), pixelOrigin.y + 1.0), rangeHi);
    if (yHi <= yLo) {
        return 0.0;
    }
    // x as a function of y: x = m * y + c.
    float m = (s.b.x - s.a.x) / (by - ay);
    float c = s.a.x - m * ay - pixelOrigin.x;  // relative to x0
    // Integrate clamp(m*y + c, 0, 1) over [yLo, yHi] by splitting at the clamp breakpoints.
    float result = 0.0;
    float ys[4] = { yLo, yLo, yHi, yHi };
    if (m != 0.0) {
        float y0 = -c / m;         // where x = 0
        float y1 = (1.0 - c) / m;  // where x = 1
        ys[1] = clamp(min(y0, y1), yLo, yHi);
        ys[2] = clamp(max(y0, y1), yLo, yHi);
    }
    for (int k = 0; k < 3; ++k) {
        float ya = ys[k];
        float yb = ys[k + 1];
        if (yb <= ya) {
            continue;
        }
        float ym = 0.5 * (ya + yb);
        float xm = clamp(m * ym + c, 0.0, 1.0);
        // Linear (or constant) within the piece: the midpoint value is the average.
        result += xm * (yb - ya);
    }
    return sign * result;
}

static inline float edgeArea(PathSegment s, float2 pixelOrigin) {
    return edgeAreaIn(s, pixelOrigin, -INFINITY, INFINITY);
}

/// Pair term for edges that may lie entirely to the right of the pixel (`eRight`, `fRight`), where
/// their x-dependence inside the pixel vanishes: the term becomes a y-overlap length or a
/// y-clipped edge area, which is far cheaper than the general form.
static inline float pairAreaClassified(PathSegment e, bool eRight, PathSegment f, bool fRight, float2 pixelOrigin);

/// Integral over y of clamp(min(x_e(y), x_f(y)) - x0, 0, 1) across the pixel row and both edges'
/// y-ranges, signed by both directions: the contribution of the edge pair to ∫∫ w_F·w_S over the
/// pixel. Piecewise linear with at most five breakpoints (the two lines crossing each other, and
/// each crossing x0 and x0 + 1), so it is integrated exactly by the midpoint rule per piece.
static inline float pairArea(PathSegment e, PathSegment f, float2 pixelOrigin) {
    e.a -= pixelOrigin;
    e.b -= pixelOrigin;
    f.a -= pixelOrigin;
    f.b -= pixelOrigin;
    pixelOrigin = float2(0.0);
    if (e.a.y == e.b.y || f.a.y == f.b.y) {
        return 0.0;
    }
    float yLo = max(max(min(e.a.y, e.b.y), min(f.a.y, f.b.y)), pixelOrigin.y);
    float yHi = min(min(max(e.a.y, e.b.y), max(f.a.y, f.b.y)), pixelOrigin.y + 1.0);
    if (yHi <= yLo) {
        return 0.0;
    }
    float sign = (e.b.y > e.a.y ? 1.0 : -1.0) * (f.b.y > f.a.y ? 1.0 : -1.0);
    float me = (e.b.x - e.a.x) / (e.b.y - e.a.y);
    float ce = e.a.x - me * e.a.y - pixelOrigin.x;
    float mf = (f.b.x - f.a.x) / (f.b.y - f.a.y);
    float cf = f.a.x - mf * f.a.y - pixelOrigin.x;
    // Breakpoints, clamped into [yLo, yHi]; unused ones collapse onto yLo.
    float ys[7];
    ys[0] = yLo;
    ys[6] = yHi;
    ys[1] = (me != mf) ? clamp((cf - ce) / (me - mf), yLo, yHi) : yLo;
    ys[2] = (me != 0.0) ? clamp(-ce / me, yLo, yHi) : yLo;
    ys[3] = (me != 0.0) ? clamp((1.0 - ce) / me, yLo, yHi) : yLo;
    ys[4] = (mf != 0.0) ? clamp(-cf / mf, yLo, yHi) : yLo;
    ys[5] = (mf != 0.0) ? clamp((1.0 - cf) / mf, yLo, yHi) : yLo;
    // Sorting network on the five interior values (indices 1..5).
    #define IPR_SWAP(i, j) { float lo = min(ys[i], ys[j]); float hi = max(ys[i], ys[j]); ys[i] = lo; ys[j] = hi; }
    IPR_SWAP(1, 2); IPR_SWAP(4, 5); IPR_SWAP(3, 5); IPR_SWAP(3, 4); IPR_SWAP(1, 4);
    IPR_SWAP(1, 3); IPR_SWAP(2, 5); IPR_SWAP(2, 4); IPR_SWAP(2, 3);
    #undef IPR_SWAP
    float result = 0.0;
    for (int k = 0; k < 6; ++k) {
        float ya = ys[k];
        float yb = ys[k + 1];
        if (yb <= ya) {
            continue;
        }
        float ym = 0.5 * (ya + yb);
        float g = clamp(min(me * ym + ce, mf * ym + cf), 0.0, 1.0);
        result += g * (yb - ya);
    }
    return sign * result;
}

static inline float pairAreaClassified(PathSegment e, bool eRight, PathSegment f, bool fRight, float2 pixelOrigin) {
    if (eRight && fRight) {
        if (e.a.y == e.b.y || f.a.y == f.b.y) {
            return 0.0;
        }
        float yLo = max(max(min(e.a.y, e.b.y), min(f.a.y, f.b.y)), pixelOrigin.y);
        float yHi = min(min(max(e.a.y, e.b.y), max(f.a.y, f.b.y)), pixelOrigin.y + 1.0);
        float sign = (e.b.y > e.a.y ? 1.0 : -1.0) * (f.b.y > f.a.y ? 1.0 : -1.0);
        return yHi > yLo ? sign * (yHi - yLo) : 0.0;
    }
    if (eRight) {
        float sign = e.b.y > e.a.y ? 1.0 : -1.0;
        return sign * edgeAreaIn(f, pixelOrigin, min(e.a.y, e.b.y), max(e.a.y, e.b.y));
    }
    if (fRight) {
        float sign = f.b.y > f.a.y ? 1.0 : -1.0;
        return sign * edgeAreaIn(e, pixelOrigin, min(f.a.y, f.b.y), max(f.a.y, f.b.y));
    }
    return pairArea(e, f, pixelOrigin);
}

// MARK: - Kernel

struct PathTileState {
    atomic_uint tileCount;
    atomic_uint tileOverflow;
    /// Signed crossing counts of the edges that lie entirely to the right of the tile and span its
    /// whole row band (the same for every pixel of the tile), per set.
    atomic_int rowWindingFill[1];
    atomic_int rowWindingStroke[1];
};

static_assert(
    PathFieldCandidateCapacity * sizeof(uint) + sizeof(PathTileState) <= 16 * 1024,
    "Path field threadgroup storage must fit the 16 KiB budget."
);

kernel void pathFieldKernel(
    texture2d<float, access::write> output [[texture(0)]],
    constant PathFieldParams &params [[buffer(0)]],
    constant PathSegment *segments [[buffer(1)]],
    uint2 gid [[thread_position_in_grid]],
    uint2 tid [[thread_position_in_threadgroup]],
    uint2 tgid [[threadgroup_position_in_grid]],
    uint tindex [[thread_index_in_threadgroup]]
) {
    threadgroup uint tileList[PathFieldCandidateCapacity];
    threadgroup PathTileState state;

    const uint segmentCount = params.segmentCount;
    const float2 origin = float2(params.originX, params.originY);
    const float2 tileOrigin = float2(tgid) * float(PathFieldTileSize) + origin;
    const float4 tileRect = float4(tileOrigin, tileOrigin + float(PathFieldTileSize));

    if (tindex == 0) {
        atomic_store_explicit(&state.tileCount, 0u, memory_order_relaxed);
        atomic_store_explicit(&state.tileOverflow, 0u, memory_order_relaxed);
    }
    if (tindex == 0) {
        atomic_store_explicit(&state.rowWindingFill[0], 0, memory_order_relaxed);
        atomic_store_explicit(&state.rowWindingStroke[0], 0, memory_order_relaxed);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    const uint threads = PathFieldTileSize * PathFieldTileSize;

    // Candidate lists and the right-side backdrop.
    //
    // Every edge overlapping the tile's rows and reaching its left edge matters for rightward
    // rays and pixel areas. Those that intersect the tile's x-range, or have a vertex inside the
    // row band, are processed per pixel (tileList). The others lie entirely to the right and span
    // the whole band, so their contribution is the same for every pixel of a row: it is folded
    // into the per-row backdrop here, cooperatively.
    int localWindingFill = 0;
    int localWindingStroke = 0;
    for (uint i = tindex; i < segmentCount; i += threads) {
        PathSegment s = segments[i];
        float4 box = segmentBox(s);
        bool rowsOverlap = box.y < tileRect.w && box.w > tileRect.y;
        if (!rowsOverlap) {
            continue;
        }
        // Exact extent of the edge within the band: it matters only if it reaches the tile's left
        // edge there; it is a per-pixel edge if it enters the tile's x-range or has a vertex in
        // the band, and a backdrop edge if it stays entirely to the right while spanning the band.
        float2 xr = xRange(s, tileRect.y, tileRect.w);
        if (xr.y < tileRect.x) {
            continue;
        }
        bool touchesX = xr.x < tileRect.z;
        bool vertexInBand = (box.y > tileRect.y && box.y < tileRect.w) || (box.w > tileRect.y && box.w < tileRect.w);
        if (touchesX || vertexInBand) {
            uint slot = atomic_fetch_add_explicit(&state.tileCount, 1u, memory_order_relaxed);
            if (slot < PathFieldCandidateCapacity) {
                tileList[slot] = i;
            } else {
                atomic_store_explicit(&state.tileOverflow, 1u, memory_order_relaxed);
            }
            continue;
        }
        // Entirely right of the tile, spanning the band: the crossing status is the same for
        // every row, and the row cover is the whole row, so one signed count per set serves
        // every pixel of the tile.
        int crossing = s.b.y > s.a.y ? 1 : -1;
        if (s.set == PathFieldSetFill) {
            localWindingFill += crossing;
        } else if (s.set == PathFieldSetStroke) {
            localWindingStroke += crossing;
        }
    }
    if (localWindingFill != 0) {
        atomic_fetch_add_explicit(&state.rowWindingFill[0], localWindingFill, memory_order_relaxed);
    }
    if (localWindingStroke != 0) {
        atomic_fetch_add_explicit(&state.rowWindingStroke[0], localWindingStroke, memory_order_relaxed);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    if (gid.x >= params.width || gid.y >= params.height) {
        return;
    }

    const bool tileFull = atomic_load_explicit(&state.tileOverflow, memory_order_relaxed) != 0u;
    const uint tileCount = tileFull ? segmentCount : atomic_load_explicit(&state.tileCount, memory_order_relaxed);
    // On overflow every pixel scans every segment, so the backdrop must not be added twice.
    const int backdropFillWinding = tileFull ? 0 : atomic_load_explicit(&state.rowWindingFill[0], memory_order_relaxed);
    const int backdropStrokeWinding = tileFull ? 0 : atomic_load_explicit(&state.rowWindingStroke[0], memory_order_relaxed);

    const uint2 texel = gid + uint2(params.outputOriginX, params.outputOriginY);

    // Exact areas of the fill and stroke sets, and of their intersection.
    //
    // With w_F, w_S ∈ {0, 1} (valid sets), 1_F·1_S = w_F·w_S, and each winding is the sum of the
    // rightward-ray crossing indicators of its edges plus the tile's backdrop count. Expanding
    // the product gives pairwise edge terms, each the integral of the clamped minimum of two
    // linear functions: closed form, no per-pixel sorting or lists.
    //
    //   a(F) = W_F + Σ_e A(e),   a(S) = W_S + Σ_f A(f),
    //   a(F∩S) = W_F·W_S + W_S·Σ_e A(e) + W_F·Σ_f A(f) + Σ_e Σ_f T(e, f).
    const float2 pixelOrigin = float2(gid) + origin;
    const float4 pixelRect = float4(pixelOrigin, pixelOrigin + 1.0);
    float sumFill = 0.0;
    float sumStroke = 0.0;
    // Edges entirely right of the pixel and spanning its row contribute a constant: count them.
    int spanFill = 0;
    int spanStroke = 0;
    uint fillEdges[PathFieldMaxPixelEdges];
    uint strokeEdges[PathFieldMaxPixelEdges];
    uint fillCount = 0;
    uint strokeCount = 0;
    bool listed = true;
    for (uint k = 0; k < tileCount; ++k) {
        uint i = tileFull ? k : tileList[k];
        PathSegment s = segments[i];
        float2 xr = xRange(s, pixelRect.y, pixelRect.w);
        if (xr.y < pixelRect.x || s.a.y == s.b.y) {
            continue;  // does not reach the pixel's row to its right, or horizontal
        }
        bool spansRow = min(s.a.y, s.b.y) <= pixelRect.y && max(s.a.y, s.b.y) >= pixelRect.w;
        bool right = xr.x >= pixelRect.z;
        int crossing = s.b.y > s.a.y ? 1 : -1;
        if (right && spansRow) {
            if (s.set == PathFieldSetFill) { spanFill += crossing; } else if (s.set == PathFieldSetStroke) { spanStroke += crossing; }
            continue;
        }
        float a = edgeArea(s, pixelOrigin);
        uint tag = right ? 0x80000000u : 0u;
        if (s.set == PathFieldSetFill) {
            sumFill += a;
            if (fillCount < PathFieldMaxPixelEdges) { fillEdges[fillCount++] = i | tag; } else { listed = false; }
        } else if (s.set == PathFieldSetStroke) {
            sumStroke += a;
            if (strokeCount < PathFieldMaxPixelEdges) { strokeEdges[strokeCount++] = i | tag; } else { listed = false; }
        }
    }
    const float wF = float(backdropFillWinding + spanFill);
    const float wS = float(backdropStrokeWinding + spanStroke);
    float areaFill = clamp(wF + sumFill, 0.0, 1.0);
    float areaStroke = clamp(wS + sumStroke, 0.0, 1.0);

    float areaBoth = 0.0;
    if (areaFill > 0.0 && areaStroke > 0.0) {
        float pairs = 0.0;
        if (listed) {
            for (uint a = 0; a < fillCount; ++a) {
                PathSegment e = segments[fillEdges[a] & 0x7FFFFFFFu];
                bool eRight = (fillEdges[a] & 0x80000000u) != 0u;
                for (uint b = 0; b < strokeCount; ++b) {
                    PathSegment f = segments[strokeEdges[b] & 0x7FFFFFFFu];
                    bool fRight = (strokeEdges[b] & 0x80000000u) != 0u;
                    pairs += pairAreaClassified(e, eRight, f, fRight, pixelOrigin);
                }
            }
        } else {
            // More listed edges than the lists hold: the same exact sum over the tile list.
            for (uint ka = 0; ka < tileCount; ++ka) {
                PathSegment e = segments[tileFull ? ka : tileList[ka]];
                if (e.set != PathFieldSetFill || e.a.y == e.b.y) { continue; }
                float2 xe = xRange(e, pixelRect.y, pixelRect.w);
                bool eSpans = min(e.a.y, e.b.y) <= pixelRect.y && max(e.a.y, e.b.y) >= pixelRect.w;
                bool eRight = xe.x >= pixelRect.z;
                if (xe.y < pixelRect.x || (eRight && eSpans)) { continue; }
                for (uint kb = 0; kb < tileCount; ++kb) {
                    PathSegment f = segments[tileFull ? kb : tileList[kb]];
                    if (f.set != PathFieldSetStroke || f.a.y == f.b.y) { continue; }
                    float2 xf = xRange(f, pixelRect.y, pixelRect.w);
                    bool fSpans = min(f.a.y, f.b.y) <= pixelRect.y && max(f.a.y, f.b.y) >= pixelRect.w;
                    bool fRight = xf.x >= pixelRect.z;
                    if (xf.y < pixelRect.x || (fRight && fSpans)) { continue; }
                    pairs += pairAreaClassified(e, eRight, f, fRight, pixelOrigin);
                }
            }
        }
        areaBoth = wF * wS + wS * sumFill + wF * sumStroke + pairs;
        areaBoth = clamp(areaBoth, 0.0, min(areaFill, areaStroke));
    }

    // Stroke over fill, integrated: Cs·a(S) + Cf·(a(F) − αs·a(F∩S)).
    float4 color = params.strokeColor * areaStroke + params.fillColor * (areaFill - params.strokeColor.a * areaBoth);
    output.write(color, texel);
}
