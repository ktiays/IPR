//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

//
//  Stroker gates: every emitted piece is a valid positive polygon; the union agrees with the
//  independent reference on a pixel grid outside a band of 2·sagitta; named adversarial cases.
//

#include "Support/TestSupport.h"

#include <random>
#include <numbers>

#include "Path/PathGeometry.h"
#include "Path/PathStroke.h"
#include "Path/PathValidity.h"
#include "Support/PolygonReference.h"
#include "Support/StrokeReference.h"

using namespace ipr::path;
using namespace iprtest;




static const double kKappa = 0.5522847498307936;

static Data circlePath(Vec2 c, double r) {
    Data d;
    const double k = kKappa * r;
    d.moveTo({ c.x + r, c.y });
    d.cubicTo({ c.x + r, c.y + k }, { c.x + k, c.y + r }, { c.x, c.y + r });
    d.cubicTo({ c.x - k, c.y + r }, { c.x - r, c.y + k }, { c.x - r, c.y });
    d.cubicTo({ c.x - r, c.y - k }, { c.x - k, c.y - r }, { c.x, c.y - r });
    d.cubicTo({ c.x + k, c.y - r }, { c.x + r, c.y - k }, { c.x + r, c.y });
    d.close();
    return d;
}

/// Double-precision simplicity (no proper edge crossings) and positive signed area.
static bool simpleAndPositive(const std::vector<Vec2> &poly) {
    const size_t n = poly.size();
    if (n < 3) {
        return false;
    }
    double area = 0.0;
    for (size_t i = 0; i < n; ++i) {
        area += poly[i].cross(poly[(i + 1) % n]);
    }
    if (area <= 0.0) {
        return false;
    }
    auto orient = [](Vec2 a, Vec2 b, Vec2 c) { return (b - a).cross(c - a); };
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = i + 1; j < n; ++j) {
            if (j == i + 1 || (i == 0 && j == n - 1)) {
                continue;
            }
            const Vec2 a = poly[i], b = poly[(i + 1) % n], c = poly[j], d = poly[(j + 1) % n];
            const double o1 = orient(a, b, c), o2 = orient(a, b, d), o3 = orient(c, d, a), o4 = orient(c, d, b);
            if (((o1 > 0 && o2 < 0) || (o1 < 0 && o2 > 0)) && ((o3 > 0 && o4 < 0) || (o3 < 0 && o4 > 0))) {
                return false;
            }
        }
    }
    return true;
}

struct StrokeResult {
    StrokePieces pieces;
    GridPolygons region;
    BooleanReport report;
};

/// Strokes, checks every piece, unions with repair.
static StrokeResult stroke(const Data &data, const StrokeStyle &style, double tolerance) {
    StrokeResult r;
    StrokeOptions options;
    options.sagitta = tolerance;
    r.pieces = strokePath(data, style, options);
    CHECK(r.pieces.ok, "%s", r.pieces.diagnostic.c_str());
    CHECK_LESS_EQUAL(r.pieces.errorBound, tolerance + 1e-12);
    Vec2 lo, hi;
    data.boundingBox(lo, hi);
    const double extent = std::max({ std::fabs(lo.x), std::fabs(lo.y), std::fabs(hi.x), std::fabs(hi.y) }) + style.width;
    Quantizer q;
    CHECK(Quantizer::forTolerance(tolerance, extent, q));
    // Every piece alone is a simple, positively oriented polygon (checked in double: a piece may
    // be arbitrarily thin, so the grid version is not the invariant).
    size_t badPieces = 0;
    for (const auto &poly : r.pieces.polygons) {
        if (!simpleAndPositive(poly)) {
            if (badPieces < 2) {
                double area = 0.0;
                for (size_t i = 0; i < poly.size(); ++i) {
                    area += poly[i].cross(poly[(i + 1) % poly.size()]);
                }
                std::printf("bad piece (area %.3e): ", 0.5 * area);
                for (const Vec2 &v : poly) {
                    std::printf("(%.12g,%.12g) ", v.x, v.y);
                }
                std::printf("\n");
            }
            ++badPieces;
        }
    }
    CHECK_EQUAL(badPieces, 0u);
    r.region = booleanWithRepair(BooleanOperation::Union, r.pieces.polygons, {}, Clipper2Lib::FillRule::NonZero, q, 3, r.report);
    CHECK(r.report.ok, "%s", r.report.diagnostic.c_str());
    CHECK(ipr::polygon::validatePolygons(r.region.paths).valid());
    return r;
}

static bool regionContains(const GridPolygons &region, Vec2 p) {
    return windingAt(region.paths, p.x * region.quantizer.scale, p.y * region.quantizer.scale) != 0;
}

/// Compares the stroked region with the reference on a grid; points whose reference verdict
/// changes within `band` of them are skipped. Returns the number of mismatches.
static int compare(const Data &data, const StrokeStyle &style, const GridPolygons &region,
                      double step, double band, const char *name) {
    Vec2 lo, hi;
    data.boundingBox(lo, hi);
    const double h = 0.5 * style.width;
    int mismatches = 0, tested = 0, skipped = 0;
    Vec2 firstBad;
    bool firstRef = false;
    for (double y = lo.y - h - 2.0; y <= hi.y + h + 2.0; y += step) {
        for (double x = lo.x - h - 2.0; x <= hi.x + h + 2.0; x += step) {
            const Vec2 p(x, y);
            const bool ref = referenceStrokeContains(data, style, p);
            bool uniform = true;
            for (int k = 0; k < 8 && uniform; ++k) {
                const double a = k * std::numbers::pi / 4.0;
                uniform = referenceStrokeContains(data, style, p + Vec2(std::cos(a), std::sin(a)) * band) == ref;
            }
            if (!uniform) {
                ++skipped;
                continue;
            }
            ++tested;
            const bool actual = regionContains(region, p);
            if (actual != ref) {
                if (mismatches == 0) {
                    firstBad = p;
                    firstRef = ref;
                }
                ++mismatches;
            }
        }
    }
    std::printf("stroke reference %s: %d tested, %d skipped in band, %d mismatches\n", name, tested, skipped, mismatches);
    if (mismatches != 0) {
        std::printf("first at %.3f, %.3f: reference %d, stroker %d\n", firstBad.x, firstBad.y, firstRef, !firstRef);
    }
    CHECK_EQUAL(mismatches, 0, "%s first mismatch at (%.3f, %.3f)", name, firstBad.x, firstBad.y);
    return mismatches;
}

static const double kTol = 1.0 / 128.0;
static const double kBand = 2.0 * kTol * 1.5;

// MARK: - Named cases

static void testCircleR10StrokedWithH20FillsTheDisc() {
    Data circle = circlePath({ 50, 50 }, 10);
    StrokeStyle style;
    style.width = 40;
    StrokeResult r = stroke(circle, style, kTol);
    // The centre region (radius 10) must be inside: a single offset strip would leave it as a hole.
    CHECK(regionContains(r.region, { 50, 51 }));
    CHECK(regionContains(r.region, { 50, 50 }));
    CHECK(regionContains(r.region, { 79, 50 }));
    CHECK_FALSE(regionContains(r.region, { 81, 50 }));
    const double area = Clipper2Lib::Area(r.region.paths) / (r.region.quantizer.scale * r.region.quantizer.scale);
    CHECK_NEAR(area, std::numbers::pi * 30.0 * 30.0, std::numbers::pi * 30.0 * 30.0 * 0.002);
    // One disc, no micro-holes.
    CHECK_EQUAL(r.region.paths.size(), 1u);
    compare(circle, style, r.region, 1.0, kBand, "circle R=10 h=20");
}

static void testBilinearFoldCounterexample() {
    // A₀=(0,2), B₀=(0,−2), A₁=(3,0), B₁=(−1,0): the point (0.25, −0.25) is swept (37.5% from B
    // toward A halfway between the segments) but lies outside both bow-tie lobes.
    std::vector<std::vector<Vec2>> pieces;
    CHECK(sweepImagePolygons({ 0, -2 }, { 0, 2 }, { -1, 0 }, { 3, 0 }, 1e-4, pieces));
    CHECK_GREATER_EQUAL(pieces.size(), 2u);
    auto contains = [&](Vec2 p) {
        for (const auto &poly : pieces) {
            Paths64 one = { Path64() };
            for (const Vec2 &v : poly) {
                one[0].push_back(Point64((int64_t)std::llround(v.x * 1e6), (int64_t)std::llround(v.y * 1e6)));
            }
            if (windingAt(one, p.x * 1e6, p.y * 1e6) != 0) {
                return true;
            }
        }
        return false;
    };
    // (0.25, −0.25) is the image of the fold point (s, u) = (0.5, 0.375), i.e. exactly on the fold
    // envelope that bounds the image; the polygonised arc is within the sagitta of it. Points just
    // inside the fold (u on either side of the fold line map to the same side) must be covered.
    const Vec2 b0(0, -2), a0(0, 2), b1(-1, 0), a1(3, 0);
    auto mapped = [&](double s, double u) {
        return b0 * ((1 - s) * (1 - u)) + a0 * ((1 - s) * u) + b1 * (s * (1 - u)) + a1 * (s * u);
    };
    CHECK_NEAR(mapped(0.5, 0.375).x, 0.25, 1e-12);
    CHECK_NEAR(mapped(0.5, 0.375).y, -0.25, 1e-12);
    CHECK(contains(mapped(0.5, 0.375 + 0.01)));
    CHECK(contains(mapped(0.5, 0.375 - 0.01)));
    bool nearFold = false;
    for (int k = 0; k < 8; ++k) {
        const double a = k * std::numbers::pi / 4.0;
        nearFold |= contains(Vec2(0.25, -0.25) + Vec2(std::cos(a), std::sin(a)) * 2e-4);
    }
    CHECK(nearFold);
    // Every point of the bilinear image is covered, and far points are not.
    std::mt19937_64 rng(5);
    std::uniform_real_distribution<double> u01(0.02, 0.98);
    for (int i = 0; i < 400; ++i) {
        const double s = u01(rng), u = u01(rng);
        const Vec2 p = mapped(s, u);
        CHECK(contains(p), "(%f,%f) from s=%f u=%f", p.x, p.y, s, u);
    }
    CHECK_FALSE(contains({ 5, 5 }));
    CHECK_FALSE(contains({ -2, -2 }));
}

static void testDoubleRootFootIsFound() {
    // c(t) = (t, t²) as a quadratic Bézier; p = (−0.202612, 0.9107) has the foot equation
    // −2(t − 0.37)²(t + 0.74) = 0: a double root that sign-change sampling misses.
    Cubic c = Cubic::quadratic({ 0, 0 }, { 0.5, 0 }, { 1, 1 });
    const Vec2 p(-0.202612, 0.9107);
    std::vector<double> roots = footParameters(c, p);
    bool found = false;
    for (double t : roots) {
        found |= std::fabs(t - 0.37) < 1e-3;
    }
    CHECK(found, "roots: %zu", roots.size());
    // Membership through that root at h = 1: |p − c(0.37)| ≈ 0.9625.
    Data d;
    d.moveTo({ 0, 0 });
    d.quadTo({ 0.5, 0 }, { 1, 1 });
    StrokeStyle style;
    style.width = 2.0;
    CHECK(referenceStrokeContains(d, style, p));
    // p itself is a boundary point of the stroke (its only foot in [0, 1] is the double root), so
    // membership is judged by the band-excluded grid comparison rather than at p exactly.
    StrokeResult r = stroke(d, style, 1.0 / 4096.0);
    compare(d, style, r.region, 0.05, 2.0 / 4096.0 * 1.5, "double root quadratic");
}

static void testRoundCuspEmitsDisc() {
    // Hodograph zero at t = 0.5: the pen rotates 180° about the cusp point (7.5, 2.5).
    Data d;
    d.moveTo({ 0, 0 });
    d.cubicTo({ 10, 0 }, { 10, 10 }, { 0, -10 });
    StrokeStyle style;
    style.width = 4;
    style.join = LineJoin::Round;
    Cubic c;
    c.p[0] = { 0, 0 }; c.p[1] = { 10, 0 }; c.p[2] = { 10, 10 }; c.p[3] = { 0, -10 };
    CHECK_EQUAL(DirectionGenerator::of(c).zeros().size(), 1u);
    StrokeResult r = stroke(d, style, kTol);
    CHECK(regionContains(r.region, { 7.5 + 1.9, 2.5 }));
    CHECK(regionContains(r.region, { 7.5, 2.5 + 1.9 }));
    compare(d, style, r.region, 0.2, kBand, "cusp");
}

static void testWideButtAndSquareCapsOnArc() {
    // Quarter circle R = 200 from (200, 0) up to (0, 200); half-width 100.
    Data d;
    d.moveTo({ 200, 0 });
    d.cubicTo({ 200, kKappa * 200 }, { kKappa * 200, 200 }, { 0, 200 });
    for (LineCap cap : { LineCap::Butt, LineCap::Square, LineCap::Round }) {
        StrokeStyle style;
        style.width = 200;
        style.cap = cap;
        StrokeResult r = stroke(d, style, kTol);
        if (cap == LineCap::Butt) {
            // The cap line is exactly y = 0 (true tangent (0, 1) at the start): first-order chord
            // error would tilt it by θ/2 and move the corner (300, 0) by about 0.25 px.
            CHECK(regionContains(r.region, { 250, 0.05 }));
            CHECK_FALSE(regionContains(r.region, { 250, -0.05 }));
            CHECK(regionContains(r.region, { 299.9, 0.05 }));
            CHECK_FALSE(regionContains(r.region, { 300.1, 0.05 }));
        }
        compare(d, style, r.region, 4.0, kBand, cap == LineCap::Butt ? "arc butt" : cap == LineCap::Square ? "arc square" : "arc round");
    }
}

static void testMiterLimitTransitions() {
    // Zigzag with corner angles 30°, 60°, 90°, 120° (angle between the segments).
    Data d;
    d.moveTo({ 0, 0 });
    Vec2 pen(0, 0);
    Vec2 dir(1, 0);
    const double angles[4] = { 30, 60, 90, 120 };
    for (double deg : angles) {
        pen = pen + dir * 60.0;
        d.lineTo(pen);
        // Turn so that the interior angle between segments is `deg`: turning angle = 180 − deg.
        const double turn = (180.0 - deg) * std::numbers::pi / 180.0;
        dir = { dir.x * std::cos(turn) - dir.y * std::sin(turn), dir.x * std::sin(turn) + dir.y * std::cos(turn) };
        // Alternate turning direction.
        dir = { dir.x, dir.y };
    }
    d.lineTo(pen + dir * 60.0);
    for (LineJoin join : { LineJoin::Miter, LineJoin::Bevel, LineJoin::Round }) {
        StrokeStyle style;
        style.width = 10;
        style.join = join;
        style.miterLimit = 3.0;  // 30° → ratio 3.86 (bevel), 60° → 2.0, 90° → 1.41, 120° → 1.15 (miter)
        StrokeResult r = stroke(d, style, kTol);
        compare(d, style, r.region, 1.0, kBand, join == LineJoin::Miter ? "zigzag miter" : join == LineJoin::Bevel ? "zigzag bevel" : "zigzag round");
    }
}

static void testSelfCrossingPath() {
    Data d;
    d.moveTo({ 0, 0 });
    d.lineTo({ 40, 40 });
    d.lineTo({ 40, 0 });
    d.lineTo({ 0, 40 });
    d.close();
    StrokeStyle style;
    style.width = 6;
    StrokeResult r = stroke(d, style, kTol);
    compare(d, style, r.region, 0.5, kBand, "self-crossing");
}

static void testCoincidentControlPointsAreNotCusps() {
    Data d;
    d.moveTo({ 0, 0 });
    d.cubicTo({ 0, 0 }, { 50, 100 }, { 100, 0 });
    Cubic c;
    c.p[0] = { 0, 0 }; c.p[1] = { 0, 0 }; c.p[2] = { 50, 100 }; c.p[3] = { 100, 0 };
    CHECK_EQUAL(DirectionGenerator::of(c).zeros().size(), 0u);
    CHECK_EQUAL(DirectionGenerator::of(c).degree, 1);
    const Vec2 t0 = unitTangent(c, 0.0);
    CHECK_NEAR(t0.x, 50.0 / std::hypot(50.0, 100.0), 1e-12);
    StrokeStyle style;
    style.width = 8;
    StrokeResult r = stroke(d, style, kTol);
    compare(d, style, r.region, 1.0, kBand, "coincident control points");
}

static void testOverlappingRectanglesKeepInteriorStrokeEdges() {
    Data d;
    d.moveTo({ 0, 0 }); d.lineTo({ 60, 0 }); d.lineTo({ 60, 40 }); d.lineTo({ 0, 40 }); d.close();
    d.moveTo({ 30, 20 }); d.lineTo({ 90, 20 }); d.lineTo({ 90, 60 }); d.lineTo({ 30, 60 }); d.close();
    StrokeStyle style;
    style.width = 4;
    StrokeResult r = stroke(d, style, kTol);
    // The first rectangle's right edge x = 60 continues inside the second rectangle.
    CHECK(regionContains(r.region, { 60, 30 }));
    CHECK(regionContains(r.region, { 45, 20 }));
    CHECK_FALSE(regionContains(r.region, { 45, 30 }));
    compare(d, style, r.region, 1.0, kBand, "overlapping rectangles");
}

static void testOpenPathHasNoClosingSegment() {
    Data d;
    d.moveTo({ 0, 0 }); d.lineTo({ 0, 50 }); d.lineTo({ 50, 50 }); d.lineTo({ 50, 0 });
    StrokeStyle style;
    style.width = 4;
    StrokeResult r = stroke(d, style, kTol);
    CHECK_FALSE(regionContains(r.region, { 25, 0 }));
    CHECK(regionContains(r.region, { 25, 50 }));
    // Butt caps end exactly at y = 0.
    CHECK(regionContains(r.region, { 0, 0.05 }));
    CHECK_FALSE(regionContains(r.region, { 0, -0.05 }));
    compare(d, style, r.region, 0.5, kBand, "open U");
}

static void testRoundJoinsAndCaps() {
    Data d;
    d.moveTo({ 0, 0 }); d.lineTo({ 40, 10 }); d.lineTo({ 20, 50 }); d.lineTo({ 60, 60 });
    StrokeStyle style;
    style.width = 12;
    style.join = LineJoin::Round;
    style.cap = LineCap::Round;
    StrokeResult r = stroke(d, style, kTol);
    compare(d, style, r.region, 1.0, kBand, "round joins and caps");
}

static void testTightArcWithWideStroke() {
    // Radius 5 quarter arc with half-width 30: the inner offset folds on every step.
    Data d;
    d.moveTo({ 5, 0 });
    d.cubicTo({ 5, kKappa * 5 }, { kKappa * 5, 5 }, { 0, 5 });
    StrokeStyle style;
    style.width = 60;
    StrokeResult r = stroke(d, style, kTol);
    compare(d, style, r.region, 1.0, kBand, "tight arc wide stroke");
}

static void testZeroLengthSubpathDots() {
    Data d;
    d.moveTo({ 10, 10 });
    d.lineTo({ 10, 10 });
    for (LineCap cap : { LineCap::Butt, LineCap::Square, LineCap::Round }) {
        StrokeStyle style;
        style.width = 6;
        style.cap = cap;
        StrokeOptions options;
        options.sagitta = kTol;
        StrokePieces pieces = strokePath(d, style, options);
        CHECK(pieces.ok);
        CHECK_EQUAL(pieces.polygons.empty(), cap == LineCap::Butt);
    }
}




int main() {
    return iprtest::runTests({
        {"testCircleR10StrokedWithH20FillsTheDisc", testCircleR10StrokedWithH20FillsTheDisc},
        {"testBilinearFoldCounterexample", testBilinearFoldCounterexample},
        {"testDoubleRootFootIsFound", testDoubleRootFootIsFound},
        {"testRoundCuspEmitsDisc", testRoundCuspEmitsDisc},
        {"testWideButtAndSquareCapsOnArc", testWideButtAndSquareCapsOnArc},
        {"testMiterLimitTransitions", testMiterLimitTransitions},
        {"testSelfCrossingPath", testSelfCrossingPath},
        {"testCoincidentControlPointsAreNotCusps", testCoincidentControlPointsAreNotCusps},
        {"testOverlappingRectanglesKeepInteriorStrokeEdges", testOverlappingRectanglesKeepInteriorStrokeEdges},
        {"testOpenPathHasNoClosingSegment", testOpenPathHasNoClosingSegment},
        {"testRoundJoinsAndCaps", testRoundJoinsAndCaps},
        {"testTightArcWithWideStroke", testTightArcWithWideStroke},
        {"testZeroLengthSubpathDots", testZeroLengthSubpathDots},
    });
}
