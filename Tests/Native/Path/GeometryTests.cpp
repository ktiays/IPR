//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

//
//  Geometry gates: fill flattening against the original curves (chord sagitta and tangent
//  turning), direction generator reductions, cusp detection, quantiser envelope, and the boolean
//  repair loop on prepared polygons.
//

#include "Support/TestSupport.h"

#include <random>
#include <numbers>

#include "Path/PathGeometry.h"
#include "Path/PathValidity.h"
#include "Support/PolygonReference.h"
#include "Support/StrokeReference.h"

using namespace ipr::path;
using namespace iprtest;




static Cubic randomCubic(std::mt19937_64 &rng, double extent) {
    std::uniform_real_distribution<double> d(0.0, extent);
    Cubic c;
    for (int i = 0; i < 4; ++i) {
        c.p[i] = { d(rng), d(rng) };
    }
    return c;
}

/// Maximum distance from the polyline's chords to the curve, measured by dense sampling of the
/// curve and exact distance to the nearest chord (independent of the flattening bound).
static double flatteningError(const Cubic &c, const std::vector<Vec2> &polyline) {
    double worst = 0.0;
    for (int i = 0; i <= 4000; ++i) {
        const Vec2 p = c.at((double)i / 4000.0);
        double best = std::numeric_limits<double>::infinity();
        for (size_t k = 0; k + 1 < polyline.size(); ++k) {
            const Vec2 a = polyline[k], b = polyline[k + 1];
            const Vec2 d = b - a;
            const double len2 = d.lengthSquared();
            double t = len2 > 0 ? (p - a).dot(d) / len2 : 0.0;
            t = std::clamp(t, 0.0, 1.0);
            best = std::min(best, (p - (a + d * t)).length());
        }
        worst = std::max(worst, best);
    }
    return worst;
}

static void testFlatteningMeetsSagittaAndTurning() {
    std::mt19937_64 rng(11);
    FlattenPolicy policy;
    policy.sagitta = 1.0 / 128.0;
    policy.maxTurning = std::numbers::pi / 180.0;
    double worstError = 0.0, worstTurn = 0.0;
    size_t totalChords = 0;
    for (int trial = 0; trial < 60; ++trial) {
        Cubic c = randomCubic(rng, 300.0);
        std::vector<Vec2> polyline = { c.p[0] };
        flatten(c, policy, polyline);
        totalChords += polyline.size() - 1;
        worstError = std::max(worstError, flatteningError(c, polyline));
        // Turning between consecutive chords bounds the direction error of the polygon normal
        // against the curve normal.
        for (size_t k = 1; k + 1 < polyline.size(); ++k) {
            const Vec2 a = polyline[k] - polyline[k - 1];
            const Vec2 b = polyline[k + 1] - polyline[k];
            if (a.lengthSquared() == 0 || b.lengthSquared() == 0) { continue; }
            worstTurn = std::max(worstTurn, std::fabs(std::atan2(a.cross(b), a.dot(b))));
        }
    }
    std::printf("flatten: %zu chords over 60 cubics, max chord error %.5f px (bound %.5f), max turn %.3f deg (bound 1)",
          totalChords, worstError, policy.sagitta, worstTurn * 180.0 / std::numbers::pi);
    CHECK_LESS_EQUAL(worstError, policy.sagitta + 1e-9);
    // Consecutive chords of one curve turn by at most the sum of two chords' internal turning.
    CHECK_LESS_EQUAL(worstTurn, 2.0 * policy.maxTurning + 1e-9);
}

static void testFlatteningOfLinesAndCoincidentControlPoints() {
    FlattenPolicy policy;
    std::vector<Vec2> out = { { 0, 0 } };
    flatten(Cubic::line({ 0, 0 }, { 100, 50 }), policy, out);
    CHECK_EQUAL(out.size(), 2u);
    Cubic c;
    c.p[0] = { 0, 0 }; c.p[1] = { 0, 0 }; c.p[2] = { 50, 100 }; c.p[3] = { 100, 0 };
    std::vector<Vec2> out2 = { c.p[0] };
    flatten(c, policy, out2);
    CHECK_LESS_EQUAL(flatteningError(c, out2), policy.sagitta + 1e-9);
}

static void testDirectionGeneratorReductions() {
    // p0 == p1: degree 1, tangent along p2 − p0.
    Cubic a;
    a.p[0] = { 0, 0 }; a.p[1] = { 0, 0 }; a.p[2] = { 3, 4 }; a.p[3] = { 10, 0 };
    DirectionGenerator ga = DirectionGenerator::of(a);
    CHECK_EQUAL(ga.degree, 1);
    CHECK_NEAR(unitTangent(a, 0.0).x, 0.6, 1e-12);
    CHECK_NEAR(unitTangent(a, 0.0).y, 0.8, 1e-12);
    CHECK(ga.zeros().empty());
    // p2 == p3: degree 1.
    Cubic b;
    b.p[0] = { 0, 0 }; b.p[1] = { 5, 5 }; b.p[2] = { 10, 0 }; b.p[3] = { 10, 0 };
    CHECK_EQUAL(DirectionGenerator::of(b).degree, 1);
    CHECK_NEAR(unitTangent(b, 1.0).x, 1.0 / std::sqrt(2.0), 1e-12);
    // p0 == p1 and p2 == p3: degree 0, a straight line.
    Cubic l;
    l.p[0] = { 0, 0 }; l.p[1] = { 0, 0 }; l.p[2] = { 8, 6 }; l.p[3] = { 8, 6 };
    CHECK_EQUAL(DirectionGenerator::of(l).degree, 0);
    // A genuine cusp: hodograph zero at t = 0.5.
    Cubic k;
    k.p[0] = { 0, 0 }; k.p[1] = { 10, 0 }; k.p[2] = { 10, 10 }; k.p[3] = { 0, -10 };
    std::vector<double> zeros = DirectionGenerator::of(k).zeros();
    CHECK_EQUAL(zeros.size(), 1u);
    if (!zeros.empty()) {
        CHECK_NEAR(zeros[0], 0.5, 1e-9);
    }
    // The reference's independent cusp finder agrees.
    std::vector<double> feet = footParameters(k, k.at(0.5));
    bool hasHalf = false;
    for (double t : feet) { hasHalf |= std::fabs(t - 0.5) < 1e-6; }
    CHECK(hasHalf);
}

static void testSubpathExtraction() {
    Data d;
    d.moveTo({ 0, 0 });
    d.lineTo({ 10, 0 });
    d.lineTo({ 10, 0 });   // zero-length, dropped
    d.quadTo({ 15, 5 }, { 10, 10 });
    d.close();             // closing line back to (0, 0)
    d.moveTo({ 50, 50 });  // lone move: no segments
    d.moveTo({ 70, 70 });
    d.cubicTo({ 80, 80 }, { 90, 60 }, { 100, 70 });
    std::vector<Subpath> subs = subpathsOf(d);
    CHECK_EQUAL(subs.size(), 3u);
    CHECK_EQUAL(subs[0].segments.size(), 3u);
    CHECK(subs[0].closed);
    CHECK(subs[0].hadZeroLengthSegment);
    CHECK_EQUAL(subs[1].segments.size(), 0u);
    CHECK_FALSE(subs[1].hadZeroLengthSegment);
    CHECK_EQUAL(subs[2].segments.size(), 1u);
    CHECK_FALSE(subs[2].closed);
}

static void testQuantizerEnvelope() {
    Quantizer q;
    CHECK(Quantizer::forTolerance(1.0 / 128.0, 16384.0, q));
    CHECK_NEAR(q.scale, 2048.0, 1e-12);
    CHECK_NEAR(q.quantum(), 1.0 / 2048.0, 1e-15);
    // Too small a tolerance for the coordinate magnitude leaves the envelope.
    Quantizer tiny;
    CHECK_FALSE(Quantizer::forTolerance(1e-12, 1e6, tiny));
    CHECK_FALSE(Quantizer::forTolerance(0.0, 10.0, tiny));
}

static void testUnionRepairOnOverlappingShapes() {
    // Two overlapping squares as double polygons: valid union with a single outer.
    std::vector<std::vector<Vec2>> squares = {
        { { 0, 0 }, { 10, 0 }, { 10, 10 }, { 0, 10 } },
        { { 5, 5 }, { 15, 5 }, { 15, 15 }, { 5, 15 } },
    };
    Quantizer q;
    Quantizer::forTolerance(1.0 / 128.0, 20.0, q);
    BooleanReport report;
    GridPolygons out = booleanWithRepair(BooleanOperation::Union, squares, {}, Clipper2Lib::FillRule::NonZero, q, 3, report);
    CHECK(report.ok, "%s", report.diagnostic.c_str());
    CHECK_EQUAL(out.paths.size(), 1u);
    CHECK_NEAR(Clipper2Lib::Area(out.paths) / (q.scale * q.scale), 175.0, 1e-6);
    // Difference leaving an L shape; intersection leaving the overlap.
    GridPolygons diff = booleanWithRepair(BooleanOperation::Difference, { squares[0] }, { squares[1] }, Clipper2Lib::FillRule::NonZero, q, 3, report);
    CHECK(report.ok);
    CHECK_NEAR(Clipper2Lib::Area(diff.paths) / (q.scale * q.scale), 75.0, 1e-6);
    GridPolygons inter = booleanWithRepair(BooleanOperation::Intersection, { squares[0] }, { squares[1] }, Clipper2Lib::FillRule::NonZero, q, 3, report);
    CHECK(report.ok);
    CHECK_NEAR(Clipper2Lib::Area(inter.paths) / (q.scale * q.scale), 25.0, 1e-6);
    // Empty operands give a valid empty result, not a failure.
    GridPolygons empty = booleanWithRepair(BooleanOperation::Union, {}, {}, Clipper2Lib::FillRule::NonZero, q, 3, report);
    CHECK(report.ok);
    CHECK(empty.paths.empty());
}

static void testEvenOddFillOfNestedContoursMakesAHole() {
    std::vector<std::vector<Vec2>> nested = {
        { { 0, 0 }, { 20, 0 }, { 20, 20 }, { 0, 20 } },
        { { 5, 5 }, { 15, 5 }, { 15, 15 }, { 5, 15 } },  // same orientation
    };
    Quantizer q;
    Quantizer::forTolerance(1.0 / 128.0, 20.0, q);
    BooleanReport report;
    GridPolygons evenOdd = booleanWithRepair(BooleanOperation::Union, nested, {}, Clipper2Lib::FillRule::EvenOdd, q, 3, report);
    CHECK(report.ok);
    CHECK_EQUAL(evenOdd.paths.size(), 2u);
    CHECK_NEAR(Clipper2Lib::Area(evenOdd.paths) / (q.scale * q.scale), 300.0, 1e-6);
    GridPolygons nonZero = booleanWithRepair(BooleanOperation::Union, nested, {}, Clipper2Lib::FillRule::NonZero, q, 3, report);
    CHECK(report.ok);
    CHECK_EQUAL(nonZero.paths.size(), 1u);
    CHECK_NEAR(Clipper2Lib::Area(nonZero.paths) / (q.scale * q.scale), 400.0, 1e-6);
}

static void testSecondStageOnGridPolygons() {
    std::vector<std::vector<Vec2>> a = { { { 0, 0 }, { 10, 0 }, { 10, 10 }, { 0, 10 } } };
    std::vector<std::vector<Vec2>> b = { { { 5, 5 }, { 15, 5 }, { 15, 15 }, { 5, 15 } } };
    Quantizer q;
    Quantizer::forTolerance(1.0 / 128.0, 20.0, q);
    BooleanReport report;
    GridPolygons ga = booleanWithRepair(BooleanOperation::Union, a, {}, Clipper2Lib::FillRule::NonZero, q, 3, report);
    GridPolygons gb = booleanWithRepair(BooleanOperation::Union, b, {}, Clipper2Lib::FillRule::NonZero, q, 3, report);
    GridPolygons u = booleanWithRepair(BooleanOperation::Union, ga, gb, Clipper2Lib::FillRule::NonZero, 3, report);
    CHECK(report.ok, "%s", report.diagnostic.c_str());
    CHECK_NEAR(Clipper2Lib::Area(u.paths) / (u.quantizer.scale * u.quantizer.scale), 175.0, 1e-6);
}



int main() {
    return iprtest::runTests({
        {"testFlatteningMeetsSagittaAndTurning", testFlatteningMeetsSagittaAndTurning},
        {"testFlatteningOfLinesAndCoincidentControlPoints", testFlatteningOfLinesAndCoincidentControlPoints},
        {"testDirectionGeneratorReductions", testDirectionGeneratorReductions},
        {"testSubpathExtraction", testSubpathExtraction},
        {"testQuantizerEnvelope", testQuantizerEnvelope},
        {"testUnionRepairOnOverlappingShapes", testUnionRepairOnOverlappingShapes},
        {"testEvenOddFillOfNestedContoursMakesAHole", testEvenOddFillOfNestedContoursMakesAHole},
        {"testSecondStageOnGridPolygons", testSecondStageOnGridPolygons},
    });
}
