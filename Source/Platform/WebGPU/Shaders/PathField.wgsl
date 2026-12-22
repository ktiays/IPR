//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// The path field kernel, ported from the Metal backend's `pathFieldKernel`
// (Metal/Shaders/PathField.metal): per-tile binning of prepared polygon edges, then per pixel the exact
// pixel-area coverage of the fill and stroke sets composited stroke over fill. The arithmetic and its
// order are Metal's. Two departures, both forced by WebGPU and neither changing a value:
// - The largest finite float stands for Metal's INFINITY in empty ranges; the comparisons it feeds
//   order the same way.
// - Texels go to a storage buffer of rows in the atlas's format, which a copy writes into the atlas slot:
//   a `bgra8unorm` storage texture needs an optional feature. Packing a unorm format rounds each channel
//   to the nearest level, as a unorm texture write does (an exact half rounds up rather than to even).
//
// Conventions (Path/PathValidity.h): polygons are valid, so the winding number is 0 or 1 on every face.
// The rightward horizontal ray from `p` crosses edge (a, b) iff (a.y <= p.y) != (b.y <= p.y) and the
// edge's x at p.y is > p.x; the crossing is signed by the edge direction (+1 when b.y > a.y).
// Horizontal edges never cross.

// Metal's `PathFieldTileSize`, `PathFieldCandidateCapacity` and `PathFieldMaxPixelEdges`.
const kTileSize: u32 = 16u;
const kCandidateCapacity: u32 = 2044u;
const kMaxPixelEdges: u32 = 8u;
// `path::FieldSet`.
const kSetFill: u32 = 1u;
const kSetStroke: u32 = 2u;
const kInfinity: f32 = 0x1.fffffep+127f;
// The atlas's format, which the output rows are packed in: `webgpu::PathFieldOutput`.
const kOutputBGRA8Unorm: u32 = 0u;
const kOutputRGBA16Unorm: u32 = 1u;
const kOutputRGBA16Float: u32 = 2u;
override outputFormat: u32 = kOutputBGRA8Unorm;

// `path::PathSegment`.
struct PathSegment {
    a: vec2f,
    b: vec2f,
    // `set` in `path::PathSegment`, a reserved word in WGSL.
    fieldSet: u32,
    padding: u32,
}

// `webgpu::PathFieldParameters`.
struct Parameters {
    width: u32,
    height: u32,
    segmentCount: u32,
    // Texels per output row (rows are padded to 256 bytes for the copy into the slot).
    rowTexels: u32,
    // The path pixel written at the output's first texel: a region of a larger raster is evaluated in
    // place.
    origin: vec2f,
    padding: vec2f,
    // Premultiplied colors.
    fillColor: vec4f,
    strokeColor: vec4f,
}

@group(0) @binding(0) var<storage, read> parameters: Parameters;
@group(0) @binding(1) var<storage, read> segments: array<PathSegment>;
@group(0) @binding(2) var<storage, read_write> output: array<u32>;

var<workgroup> tileList: array<u32, kCandidateCapacity>;
var<workgroup> tileCount: atomic<u32>;
var<workgroup> tileOverflow: atomic<u32>;
// Signed crossing counts of the edges entirely right of the tile that span its row band, per set.
var<workgroup> rowWindingFill: atomic<i32>;
var<workgroup> rowWindingStroke: atomic<i32>;

fn segmentBox(s: PathSegment) -> vec4f {
    return vec4f(min(s.a, s.b), max(s.a, s.b));
}

// The x-range covered by the edge over its overlap with [yLo, yHi], or an empty range (min > max).
fn xRange(s: PathSegment, yLo: f32, yHi: f32) -> vec2f {
    let ay = s.a.y;
    let by = s.b.y;
    let lo = max(min(ay, by), yLo);
    let hi = min(max(ay, by), yHi);
    if (hi < lo || (hi == lo && ay != by && (lo == max(ay, by) || hi == min(ay, by)) && hi != max(ay, by))) {
        return vec2f(kInfinity, -kInfinity);
    }
    if (ay == by) {
        if (ay >= yLo && ay < yHi) {
            return vec2f(min(s.a.x, s.b.x), max(s.a.x, s.b.x));
        }
        return vec2f(kInfinity, -kInfinity);
    }
    if (hi <= lo) {
        return vec2f(kInfinity, -kInfinity);
    }
    let m = (s.b.x - s.a.x) / (by - ay);
    let x0 = s.a.x + (lo - ay) * m;
    let x1 = s.a.x + (hi - ay) * m;
    return vec2f(min(x0, x1), max(x0, x1));
}

// Integral over y of clamp(x_e(y) - x0, 0, 1) across the edge's overlap with the pixel row, signed by
// the edge direction.
fn edgeAreaIn(segment: PathSegment, pixelOrigin: vec2f, rangeLoIn: f32, rangeHiIn: f32) -> f32 {
    var s = segment;
    s.a -= pixelOrigin;
    s.b -= pixelOrigin;
    let rangeLo = rangeLoIn - pixelOrigin.y;
    let rangeHi = rangeHiIn - pixelOrigin.y;
    let ay = s.a.y;
    let by = s.b.y;
    if (ay == by) {
        return 0.0;
    }
    let sign = select(-1.0, 1.0, by > ay);
    let yLo = max(max(min(ay, by), 0.0), rangeLo);
    let yHi = min(min(max(ay, by), 1.0), rangeHi);
    if (yHi <= yLo) {
        return 0.0;
    }
    let m = (s.b.x - s.a.x) / (by - ay);
    let c = s.a.x - m * ay;
    var ys = array<f32, 4>(yLo, yLo, yHi, yHi);
    if (m != 0.0) {
        let y0 = -c / m;
        let y1 = (1.0 - c) / m;
        ys[1] = clamp(min(y0, y1), yLo, yHi);
        ys[2] = clamp(max(y0, y1), yLo, yHi);
    }
    var result = 0.0;
    for (var k = 0; k < 3; k += 1) {
        let ya = ys[k];
        let yb = ys[k + 1];
        if (yb <= ya) {
            continue;
        }
        let ym = 0.5 * (ya + yb);
        let xm = clamp(m * ym + c, 0.0, 1.0);
        result += xm * (yb - ya);
    }
    return sign * result;
}

fn edgeArea(s: PathSegment, pixelOrigin: vec2f) -> f32 {
    return edgeAreaIn(s, pixelOrigin, -kInfinity, kInfinity);
}

// Integral over y of clamp(min(x_e(y), x_f(y)) - x0, 0, 1) across the pixel row and both edges'
// y-ranges, signed by both directions.
fn pairArea(eIn: PathSegment, fIn: PathSegment, pixelOrigin: vec2f) -> f32 {
    var e = eIn;
    var f = fIn;
    e.a -= pixelOrigin;
    e.b -= pixelOrigin;
    f.a -= pixelOrigin;
    f.b -= pixelOrigin;
    if (e.a.y == e.b.y || f.a.y == f.b.y) {
        return 0.0;
    }
    let yLo = max(max(min(e.a.y, e.b.y), min(f.a.y, f.b.y)), 0.0);
    let yHi = min(min(max(e.a.y, e.b.y), max(f.a.y, f.b.y)), 1.0);
    if (yHi <= yLo) {
        return 0.0;
    }
    let sign = select(-1.0, 1.0, e.b.y > e.a.y) * select(-1.0, 1.0, f.b.y > f.a.y);
    let me = (e.b.x - e.a.x) / (e.b.y - e.a.y);
    let ce = e.a.x - me * e.a.y;
    let mf = (f.b.x - f.a.x) / (f.b.y - f.a.y);
    let cf = f.a.x - mf * f.a.y;
    var ys: array<f32, 7>;
    ys[0] = yLo;
    ys[6] = yHi;
    ys[1] = select(yLo, clamp((cf - ce) / (me - mf), yLo, yHi), me != mf);
    ys[2] = select(yLo, clamp(-ce / me, yLo, yHi), me != 0.0);
    ys[3] = select(yLo, clamp((1.0 - ce) / me, yLo, yHi), me != 0.0);
    ys[4] = select(yLo, clamp(-cf / mf, yLo, yHi), mf != 0.0);
    ys[5] = select(yLo, clamp((1.0 - cf) / mf, yLo, yHi), mf != 0.0);
    // Metal's sorting network on the five interior values.
    let pairs = array<vec2u, 9>(
        vec2u(1u, 2u), vec2u(4u, 5u), vec2u(3u, 5u), vec2u(3u, 4u), vec2u(1u, 4u),
        vec2u(1u, 3u), vec2u(2u, 5u), vec2u(2u, 4u), vec2u(2u, 3u)
    );
    for (var p = 0u; p < 9u; p += 1u) {
        let i = pairs[p].x;
        let j = pairs[p].y;
        let lo = min(ys[i], ys[j]);
        let hi = max(ys[i], ys[j]);
        ys[i] = lo;
        ys[j] = hi;
    }
    var result = 0.0;
    for (var k = 0; k < 6; k += 1) {
        let ya = ys[k];
        let yb = ys[k + 1];
        if (yb <= ya) {
            continue;
        }
        let ym = 0.5 * (ya + yb);
        let g = clamp(min(me * ym + ce, mf * ym + cf), 0.0, 1.0);
        result += g * (yb - ya);
    }
    return sign * result;
}

// The pair term for edges that may lie entirely right of the pixel, where their x-dependence vanishes.
fn pairAreaClassified(e: PathSegment, eRight: bool, f: PathSegment, fRight: bool, pixelOrigin: vec2f) -> f32 {
    if (eRight && fRight) {
        if (e.a.y == e.b.y || f.a.y == f.b.y) {
            return 0.0;
        }
        let yLo = max(max(min(e.a.y, e.b.y), min(f.a.y, f.b.y)), pixelOrigin.y);
        let yHi = min(min(max(e.a.y, e.b.y), max(f.a.y, f.b.y)), pixelOrigin.y + 1.0);
        let sign = select(-1.0, 1.0, e.b.y > e.a.y) * select(-1.0, 1.0, f.b.y > f.a.y);
        return select(0.0, sign * (yHi - yLo), yHi > yLo);
    }
    if (eRight) {
        let sign = select(-1.0, 1.0, e.b.y > e.a.y);
        return sign * edgeAreaIn(f, pixelOrigin, min(e.a.y, e.b.y), max(e.a.y, e.b.y));
    }
    if (fRight) {
        let sign = select(-1.0, 1.0, f.b.y > f.a.y);
        return sign * edgeAreaIn(e, pixelOrigin, min(f.a.y, f.b.y), max(f.a.y, f.b.y));
    }
    return pairArea(e, f, pixelOrigin);
}

@compute @workgroup_size(16, 16)
fn pathFieldKernel(
    @builtin(global_invocation_id) gid3: vec3u,
    @builtin(workgroup_id) tgid3: vec3u,
    @builtin(local_invocation_index) tindex: u32
) {
    let gid = gid3.xy;
    let segmentCount = parameters.segmentCount;
    let origin = parameters.origin;
    let tileOrigin = vec2f(tgid3.xy) * f32(kTileSize) + origin;
    let tileRect = vec4f(tileOrigin, tileOrigin + f32(kTileSize));

    if (tindex == 0u) {
        atomicStore(&tileCount, 0u);
        atomicStore(&tileOverflow, 0u);
        atomicStore(&rowWindingFill, 0);
        atomicStore(&rowWindingStroke, 0);
    }
    workgroupBarrier();

    let threads = kTileSize * kTileSize;
    // Candidate lists and the right-side backdrop, cooperatively.
    var localWindingFill = 0;
    var localWindingStroke = 0;
    for (var i = tindex; i < segmentCount; i += threads) {
        let s = segments[i];
        let box = segmentBox(s);
        let rowsOverlap = box.y < tileRect.w && box.w > tileRect.y;
        if (!rowsOverlap) {
            continue;
        }
        let xr = xRange(s, tileRect.y, tileRect.w);
        if (xr.y < tileRect.x) {
            continue;
        }
        let touchesX = xr.x < tileRect.z;
        let vertexInBand = (box.y > tileRect.y && box.y < tileRect.w) || (box.w > tileRect.y && box.w < tileRect.w);
        if (touchesX || vertexInBand) {
            let slot = atomicAdd(&tileCount, 1u);
            if (slot < kCandidateCapacity) {
                tileList[slot] = i;
            } else {
                atomicStore(&tileOverflow, 1u);
            }
            continue;
        }
        let crossing = select(-1, 1, s.b.y > s.a.y);
        if (s.fieldSet == kSetFill) {
            localWindingFill += crossing;
        } else if (s.fieldSet == kSetStroke) {
            localWindingStroke += crossing;
        }
    }
    if (localWindingFill != 0) {
        atomicAdd(&rowWindingFill, localWindingFill);
    }
    if (localWindingStroke != 0) {
        atomicAdd(&rowWindingStroke, localWindingStroke);
    }
    workgroupBarrier();

    let tileFull = atomicLoad(&tileOverflow) != 0u;
    let listedCount = select(atomicLoad(&tileCount), segmentCount, tileFull);
    // On overflow every pixel scans every segment, so the backdrop must not be added twice.
    let backdropFillWinding = select(atomicLoad(&rowWindingFill), 0, tileFull);
    let backdropStrokeWinding = select(atomicLoad(&rowWindingStroke), 0, tileFull);

    if (gid.x >= parameters.width || gid.y >= parameters.height) {
        return;
    }

    let pixelOrigin = vec2f(gid) + origin;
    let pixelRect = vec4f(pixelOrigin, pixelOrigin + 1.0);
    var sumFill = 0.0;
    var sumStroke = 0.0;
    var spanFill = 0;
    var spanStroke = 0;
    var fillEdges: array<u32, kMaxPixelEdges>;
    var strokeEdges: array<u32, kMaxPixelEdges>;
    var fillCount = 0u;
    var strokeCount = 0u;
    var listed = true;
    for (var k = 0u; k < listedCount; k += 1u) {
        let i = select(tileList[k], k, tileFull);
        let s = segments[i];
        let xr = xRange(s, pixelRect.y, pixelRect.w);
        if (xr.y < pixelRect.x || s.a.y == s.b.y) {
            continue;
        }
        let spansRow = min(s.a.y, s.b.y) <= pixelRect.y && max(s.a.y, s.b.y) >= pixelRect.w;
        let right = xr.x >= pixelRect.z;
        let crossing = select(-1, 1, s.b.y > s.a.y);
        if (right && spansRow) {
            if (s.fieldSet == kSetFill) {
                spanFill += crossing;
            } else if (s.fieldSet == kSetStroke) {
                spanStroke += crossing;
            }
            continue;
        }
        let a = edgeArea(s, pixelOrigin);
        let tag = select(0u, 0x80000000u, right);
        if (s.fieldSet == kSetFill) {
            sumFill += a;
            if (fillCount < kMaxPixelEdges) {
                fillEdges[fillCount] = i | tag;
                fillCount += 1u;
            } else {
                listed = false;
            }
        } else if (s.fieldSet == kSetStroke) {
            sumStroke += a;
            if (strokeCount < kMaxPixelEdges) {
                strokeEdges[strokeCount] = i | tag;
                strokeCount += 1u;
            } else {
                listed = false;
            }
        }
    }
    let wF = f32(backdropFillWinding + spanFill);
    let wS = f32(backdropStrokeWinding + spanStroke);
    let areaFill = clamp(wF + sumFill, 0.0, 1.0);
    let areaStroke = clamp(wS + sumStroke, 0.0, 1.0);

    var areaBoth = 0.0;
    if (areaFill > 0.0 && areaStroke > 0.0) {
        var pairs = 0.0;
        if (listed) {
            for (var a = 0u; a < fillCount; a += 1u) {
                let e = segments[fillEdges[a] & 0x7FFFFFFFu];
                let eRight = (fillEdges[a] & 0x80000000u) != 0u;
                for (var b = 0u; b < strokeCount; b += 1u) {
                    let f = segments[strokeEdges[b] & 0x7FFFFFFFu];
                    let fRight = (strokeEdges[b] & 0x80000000u) != 0u;
                    pairs += pairAreaClassified(e, eRight, f, fRight, pixelOrigin);
                }
            }
        } else {
            // More listed edges than the lists hold: the same exact sum over the tile list.
            for (var ka = 0u; ka < listedCount; ka += 1u) {
                let e = segments[select(tileList[ka], ka, tileFull)];
                if (e.fieldSet != kSetFill || e.a.y == e.b.y) {
                    continue;
                }
                let xe = xRange(e, pixelRect.y, pixelRect.w);
                let eSpans = min(e.a.y, e.b.y) <= pixelRect.y && max(e.a.y, e.b.y) >= pixelRect.w;
                let eRight = xe.x >= pixelRect.z;
                if (xe.y < pixelRect.x || (eRight && eSpans)) {
                    continue;
                }
                for (var kb = 0u; kb < listedCount; kb += 1u) {
                    let f = segments[select(tileList[kb], kb, tileFull)];
                    if (f.fieldSet != kSetStroke || f.a.y == f.b.y) {
                        continue;
                    }
                    let xf = xRange(f, pixelRect.y, pixelRect.w);
                    let fSpans = min(f.a.y, f.b.y) <= pixelRect.y && max(f.a.y, f.b.y) >= pixelRect.w;
                    let fRight = xf.x >= pixelRect.z;
                    if (xf.y < pixelRect.x || (fRight && fSpans)) {
                        continue;
                    }
                    pairs += pairAreaClassified(e, eRight, f, fRight, pixelOrigin);
                }
            }
        }
        areaBoth = wF * wS + wS * sumFill + wF * sumStroke + pairs;
        areaBoth = clamp(areaBoth, 0.0, min(areaFill, areaStroke));
    }

    // Stroke over fill, integrated: Cs·a(S) + Cf·(a(F) − αs·a(F∩S)).
    let color = parameters.strokeColor * areaStroke + parameters.fillColor * (areaFill - parameters.strokeColor.a * areaBoth);
    let texel = gid.y * parameters.rowTexels + gid.x;
    if (outputFormat == kOutputBGRA8Unorm) {
        output[texel] = pack4x8unorm(color.bgra);
    } else if (outputFormat == kOutputRGBA16Unorm) {
        output[2u * texel] = pack2x16unorm(color.rg);
        output[2u * texel + 1u] = pack2x16unorm(color.ba);
    } else {
        output[2u * texel] = pack2x16float(color.rg);
        output[2u * texel + 1u] = pack2x16float(color.ba);
    }
}
