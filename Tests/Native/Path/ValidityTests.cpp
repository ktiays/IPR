//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

//
//  Validity-check gates: named arrangements with known verdicts, agreement with an independent
//  brute-force reference on random Clipper2 outputs, and validator timing.
//

#include "Support/TestSupport.h"

#include <chrono>
#include <random>
#include <numbers>

#include "Path/PathValidity.h"
#include "Support/PolygonReference.h"

using namespace ipr::polygon;
using namespace iprtest;




static const char *failureName(ValidityFailure f) {
    switch (f) {
        case ValidityFailure::None: return "none";
        case ValidityFailure::CoordinateRange: return "coordinate range";
        case ValidityFailure::ProperCrossing: return "proper crossing";
        case ValidityFailure::CollinearOverlap: return "collinear overlap";
        case ValidityFailure::WindingOutOfRange: return "winding out of range";
    }
}

// MARK: - Named arrangements

static void testPositiveSquareIsValid() {
    Paths64 paths = { rectangle(0, 0, 4, 4) };
    ValidityReport r = validatePolygons(paths);
    CHECK(r.valid(), "%", failureName(r.failure));
    CHECK_EQUAL(r.splitCount, 0u);
}

static void testReversedSquareHasWindingMinusOne() {
    // Orientation matters: the evaluators require winding +1, so a clockwise-only set is invalid.
    Paths64 paths = { rectangle(0, 0, 4, 4, true) };
    ValidityReport r = validatePolygons(paths);
    CHECK_EQUAL(r.failure, ValidityFailure::WindingOutOfRange);
    CHECK(r.windingLeft == -1 || r.windingRight == -1);
}

static void testOuterWithHoleIsValid() {
    Paths64 paths = { rectangle(0, 0, 10, 10), rectangle(3, 3, 7, 7, true) };
    ValidityReport r = validatePolygons(paths);
    CHECK(r.valid(), "%", failureName(r.failure));
}

static void testPositiveNestedInPositiveWithoutHoleIsInvalid() {
    Paths64 paths = { rectangle(0, 0, 10, 10), rectangle(3, 3, 7, 7) };
    ValidityReport r = validatePolygons(paths);
    CHECK_EQUAL(r.failure, ValidityFailure::WindingOutOfRange);
    CHECK(r.windingLeft == 2 || r.windingRight == 2);
}

static void testProperCrossingIsInvalid() {
    Paths64 paths = { rectangle(0, 0, 4, 4), rectangle(2, 2, 6, 6) };
    ValidityReport r = validatePolygons(paths);
    CHECK_EQUAL(r.failure, ValidityFailure::ProperCrossing);
}

static void testCollinearOverlapIsInvalid() {
    // Two squares sharing the edge x = 4 over y in [1, 3]: touching along a length.
    Paths64 paths = { rectangle(0, 0, 4, 4), rectangle(4, 1, 8, 3) };
    ValidityReport r = validatePolygons(paths);
    CHECK_EQUAL(r.failure, ValidityFailure::CollinearOverlap);
}

/// The split squares [0,2]² and [1,3]² with boundaries broken at (2,1) and (1,2): no proper
/// crossings, no collinear overlaps, only shared vertices, but winding 2 on [1,2]².
static Paths64 splitSquaresTwoContours() {
    Path64 a = { { 0, 0 }, { 2, 0 }, { 2, 1 }, { 2, 2 }, { 1, 2 }, { 0, 2 } };
    Path64 b = { { 1, 1 }, { 2, 1 }, { 3, 1 }, { 3, 3 }, { 1, 3 }, { 1, 2 } };
    return { a, b };
}

static void testSplitSquaresAsTwoContoursAreInvalid() {
    Paths64 paths = splitSquaresTwoContours();
    ValidityReport r = validatePolygons(paths);
    CHECK_EQUAL(r.failure, ValidityFailure::WindingOutOfRange, "%", failureName(r.failure));
    CHECK(r.windingLeft == 2 || r.windingRight == 2);
}

static void testSplitSquaresAsOneContourAreInvalid() {
    // Traverse both loops as a single contour through the shared vertex (2,1): positive signed
    // area, no crossings, still winding 2 on the overlap. A per-contour orientation shortcut
    // would accept this; the two-sided winding must not.
    Path64 one = { { 0, 0 }, { 2, 0 }, { 2, 1 }, { 3, 1 }, { 3, 3 }, { 1, 3 }, { 1, 2 }, { 1, 1 },
                   { 2, 1 }, { 2, 2 }, { 1, 2 }, { 0, 2 } };
    Paths64 paths = { one };
    ValidityReport r = validatePolygons(paths);
    CHECK_EQUAL(r.failure, ValidityFailure::WindingOutOfRange, "%", failureName(r.failure));
    CHECK(r.windingLeft == 2 || r.windingRight == 2);
}

static void testTouchingLobesAreValid() {
    // Two positive triangles sharing the vertex (4,4): the union output for a filled figure-eight.
    Path64 left = { { 0, 0 }, { 4, 4 }, { 0, 8 } };
    Path64 right = { { 8, 8 }, { 4, 4 }, { 8, 0 } };
    Paths64 paths = { left, right };
    ValidityReport r = validatePolygons(paths);
    CHECK(r.valid(), "%s %d %d", failureName(r.failure), r.windingLeft, r.windingRight);
}

static void testRawBowTieContourIsInvalid() {
    // A crossing figure-eight split at its crossing and traced as one contour has winding +1 in
    // one lobe and −1 in the other. (Tracing (0,0),(4,4),(8,0),(8,8),(4,4),(0,8) instead gives two
    // positive lobes that merely touch, which is valid.)
    Path64 bow = { { 0, 0 }, { 4, 4 }, { 8, 8 }, { 8, 0 }, { 4, 4 }, { 0, 8 } };
    Paths64 paths = { bow };
    ValidityReport r = validatePolygons(paths);
    CHECK_EQUAL(r.failure, ValidityFailure::WindingOutOfRange);
    CHECK(r.windingLeft == -1 || r.windingRight == -1);
}

static void testOuterAndHoleTouchingAtVertexIsValid() {
    Path64 outer = { { 0, 0 }, { 10, 0 }, { 10, 10 }, { 0, 10 } };
    // Hole (clockwise) whose corner touches the outer's corner (10,10).
    Path64 hole = { { 10, 10 }, { 6, 10 }, { 6, 6 }, { 10, 6 } };
    // The hole shares the edges x=10 (y 6..10) and y=10 (x 6..10) with the outer: collinear
    // overlap, so this configuration is invalid; a vertex-only touch is tested below.
    Paths64 paths = { outer, hole };
    ValidityReport r = validatePolygons(paths);
    CHECK_EQUAL(r.failure, ValidityFailure::CollinearOverlap);

    // Clockwise (negative area) quadrilateral touching the outer only at (10,10).
    Path64 hole2 = { { 10, 10 }, { 9, 7 }, { 8, 6 }, { 7, 9 } };
    Paths64 paths2 = { outer, hole2 };
    ValidityReport r2 = validatePolygons(paths2);
    CHECK(r2.valid(), "%s %d %d", failureName(r2.failure), r2.windingLeft, r2.windingRight);
}

static void testTJunctionIsSplitThenJudged() {
    // A triangle outside the square whose apex touches the square's right edge interior.
    Path64 square = rectangle(0, 0, 4, 4);
    Path64 spike = { { 4, 2 }, { 8, 0 }, { 8, 4 } };
    Paths64 outside = { square, spike };
    ValidityReport r = validatePolygons(outside);
    CHECK(r.valid(), "%s %d %d", failureName(r.failure), r.windingLeft, r.windingRight);
    CHECK_EQUAL(r.splitCount, 1u);
    // The square's edge (4,0)→(4,4) now carries the vertex (4,2).
    CHECK_EQUAL(outside[0].size(), 5u);

    // The same apex touching from inside the square doubles the winding on the spike's interior.
    Path64 inner = { { 4, 2 }, { 1, 3 }, { 1, 1 } };
    Paths64 inside = { square, inner };
    ValidityReport r2 = validatePolygons(inside);
    CHECK_EQUAL(r2.failure, ValidityFailure::WindingOutOfRange);
}

static void testHorizontalEdgesWithVerticesAtMidpointHeight() {
    // An L-shape: horizontal edges whose neighbours' vertices sit at the ray height of other
    // horizontal edges' midpoints.
    Path64 l = { { 0, 0 }, { 6, 0 }, { 6, 2 }, { 2, 2 }, { 2, 6 }, { 0, 6 } };
    Paths64 paths = { l };
    ValidityReport r = validatePolygons(paths);
    CHECK(r.valid(), "%s %d %d", failureName(r.failure), r.windingLeft, r.windingRight);
    // A hole whose top edge is level with the outer's inner corner (2,2).
    Path64 hole = { { 1, 1 }, { 1, 2 }, { 1, 3 }, { 3, 3 }, { 3, 1 } };
    // Wait: (1,3),(3,3) top edge at y=3; make a hole level with y=2 instead.
    Path64 hole2 = { { 3, 1 }, { 3, 2 }, { 5, 2 }, { 5, 1 } };
    // hole2's top edge y=2 overlaps the outer's edge (6,2)→(2,2) collinearly: invalid by design.
    Paths64 paths2 = { l, hole2 };
    ValidityReport r2 = validatePolygons(paths2);
    CHECK_EQUAL(r2.failure, ValidityFailure::CollinearOverlap);
    (void)hole;
}

static void testDegeneratePathsAreDropped() {
    Path64 single = { Point64(1, 1) };
    Path64 pair = { Point64(1, 1), Point64(2, 2) };
    Path64 repeated = { Point64(5, 5), Point64(5, 5), Point64(5, 5) };
    Paths64 paths = { rectangle(0, 0, 4, 4), single, pair, repeated };
    ValidityReport r = validatePolygons(paths);
    CHECK(r.valid(), "%", failureName(r.failure));
    CHECK_EQUAL(r.droppedPathCount, 3u);
    CHECK_EQUAL(paths.size(), 1u);
}

static void testCoordinateRangeIsRejected() {
    Path64 tri = { Point64(int64_t(0), int64_t(0)), Point64(kValidityCoordinateLimit + 1, int64_t(0)), Point64(int64_t(0), int64_t(5)) };
    Paths64 paths = { tri };
    ValidityReport r = validatePolygons(paths);
    CHECK_EQUAL(r.failure, ValidityFailure::CoordinateRange);
}

// MARK: - Agreement with the brute-force reference on Clipper2 output

static void testAgreesWithBruteForceOnRandomUnions() {
    std::mt19937_64 rng(12345);
    int agree = 0, disagree = 0, invalidOutputs = 0, total = 0;
    for (int trial = 0; trial < 200; ++trial) {
        Paths64 subjects;
        const int shapes = 1 + (int)(rng() % 6);
        for (int s = 0; s < shapes; ++s) {
            const double cx = 500.0 + (double)(rng() % 1000);
            const double cy = 500.0 + (double)(rng() % 1000);
            if (rng() % 3 == 0) {
                subjects.push_back(randomWalk(rng, cx, cy, 400.0, 6 + (int)(rng() % 10)));
            } else {
                subjects.push_back(randomStar(rng, cx, cy, 100.0, 500.0, 5 + (int)(rng() % 12)));
            }
        }
        Paths64 out = Clipper2Lib::Union(subjects, Clipper2Lib::FillRule::NonZero);
        Paths64 copy = out;
        ValidityReport r = validatePolygons(copy);
        BruteValidity b = bruteForceValidity(out);
        ++total;
        if (!r.valid()) {
            ++invalidOutputs;
        }
        if (r.valid() == b.valid) {
            ++agree;
        } else {
            ++disagree;
            std::printf("disagreement trial %d: validator=%s brute=%s (%d..%d)", trial,
                  failureName(r.failure), b.reason.c_str(), b.minWinding, b.maxWinding);
        }
    }
    std::printf("pathValidity random unions: %d trials, %d agree, %d disagree, %d invalid outputs",
          total, agree, disagree, invalidOutputs);
    CHECK_EQUAL(disagree, 0);
}

static void testAgreesWithBruteForceOnNamedCases() {
    struct Case { const char *name; Paths64 paths; };
    std::vector<Case> cases = {
        { "square", { rectangle(0, 0, 4, 4) } },
        { "hole", { rectangle(0, 0, 10, 10), rectangle(3, 3, 7, 7, true) } },
        { "nested", { rectangle(0, 0, 10, 10), rectangle(3, 3, 7, 7) } },
        { "split squares", splitSquaresTwoContours() },
        { "lobes", { { { 0, 0 }, { 4, 4 }, { 0, 8 } }, { { 8, 8 }, { 4, 4 }, { 8, 0 } } } },
        { "bow tie", { { { 0, 0 }, { 4, 4 }, { 8, 8 }, { 8, 0 }, { 4, 4 }, { 0, 8 } } } },
        { "touching lobes one contour", { { { 0, 0 }, { 4, 4 }, { 8, 0 }, { 8, 8 }, { 4, 4 }, { 0, 8 } } } },
    };
    for (Case &c : cases) {
        Paths64 copy = c.paths;
        ValidityReport r = validatePolygons(copy);
        BruteValidity b = bruteForceValidity(c.paths);
        CHECK_EQUAL(r.valid(), b.valid, "%s: validator=%s brute=%s", c.name, failureName(r.failure), b.reason.c_str());
    }
}

// MARK: - Clipper2 rounding model

// With Clipper2 2.0.1, output vertices stay within two quanta of the exact boundary.
// The geometry pipeline charges two quanta per boolean stage on that basis.
static void testBoundaryDisplacementIsWithinTwoQuanta() {
    std::mt19937_64 rng(31337);
    double worst = 0.0;
    for (int trial = 0; trial < 500; ++trial) {
        Paths64 subjects;
        const int shapes = 1 + (int)(rng() % 8);
        for (int s = 0; s < shapes; ++s) {
            const double cx = 500.0 + (double)(rng() % 2000);
            const double cy = 500.0 + (double)(rng() % 2000);
            if (rng() % 2 == 0) {
                subjects.push_back(randomWalk(rng, cx, cy, 600.0, 5 + (int)(rng() % 20)));
            } else {
                subjects.push_back(randomStar(rng, cx, cy, 50.0, 700.0, 4 + (int)(rng() % 30)));
            }
        }
        Paths64 out = Clipper2Lib::Union(subjects, Clipper2Lib::FillRule::NonZero);
        worst = std::max(worst, maxDistanceToInputEdges(subjects, out));
    }
    CHECK_LESS_EQUAL(worst, 2.0);
}

// MARK: - Timing

static void testValidatorTimingOnGlyphDenseInput() {
    std::mt19937_64 rng(777);
    Paths64 subjects;
    // 1500 small stars (glyph-like density) plus a few long diagonals.
    for (int i = 0; i < 1500; ++i) {
        const double cx = 100.0 + (double)(rng() % 20000);
        const double cy = 100.0 + (double)(rng() % 20000);
        subjects.push_back(randomStar(rng, cx, cy, 20.0, 60.0, 12 + (int)(rng() % 12)));
    }
    for (int i = 0; i < 6; ++i) {
        const int64_t base = (int64_t)i * 3000;
        Path64 diag = { Point64(int64_t(0), base), Point64(int64_t(20000), base + 20000), Point64(int64_t(19990), base + 20000), Point64(int64_t(-10), base) };
        subjects.push_back(diag);
    }
    // Raster-grid quantisation keeps the union valid, so both steps run to completion.
    for (Path64 &p : subjects) {
        for (Point64 &v : p) {
            v.x *= 64;
            v.y *= 64;
        }
    }
    Paths64 out = Clipper2Lib::Union(subjects, Clipper2Lib::FillRule::NonZero);
    size_t edgeCount = 0;
    for (const Path64 &p : out) {
        edgeCount += p.size();
    }
    const auto t0 = std::chrono::steady_clock::now();
    ValidityReport r = validatePolygons(out);
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    std::printf("pathValidity timing: %zu edges, %zu paths, %.2f ms, result=%s splits=%zu",
          edgeCount, out.size(), ms, failureName(r.failure), r.splitCount);
    CHECK(r.valid(), "%", failureName(r.failure));
}



int main() {
    return iprtest::runTests({
        {"testPositiveSquareIsValid", testPositiveSquareIsValid},
        {"testReversedSquareHasWindingMinusOne", testReversedSquareHasWindingMinusOne},
        {"testOuterWithHoleIsValid", testOuterWithHoleIsValid},
        {"testPositiveNestedInPositiveWithoutHoleIsInvalid", testPositiveNestedInPositiveWithoutHoleIsInvalid},
        {"testProperCrossingIsInvalid", testProperCrossingIsInvalid},
        {"testCollinearOverlapIsInvalid", testCollinearOverlapIsInvalid},
        {"testSplitSquaresAsTwoContoursAreInvalid", testSplitSquaresAsTwoContoursAreInvalid},
        {"testSplitSquaresAsOneContourAreInvalid", testSplitSquaresAsOneContourAreInvalid},
        {"testTouchingLobesAreValid", testTouchingLobesAreValid},
        {"testRawBowTieContourIsInvalid", testRawBowTieContourIsInvalid},
        {"testOuterAndHoleTouchingAtVertexIsValid", testOuterAndHoleTouchingAtVertexIsValid},
        {"testTJunctionIsSplitThenJudged", testTJunctionIsSplitThenJudged},
        {"testHorizontalEdgesWithVerticesAtMidpointHeight", testHorizontalEdgesWithVerticesAtMidpointHeight},
        {"testDegeneratePathsAreDropped", testDegeneratePathsAreDropped},
        {"testCoordinateRangeIsRejected", testCoordinateRangeIsRejected},
        {"testAgreesWithBruteForceOnRandomUnions", testAgreesWithBruteForceOnRandomUnions},
        {"testAgreesWithBruteForceOnNamedCases", testAgreesWithBruteForceOnNamedCases},
        {"testBoundaryDisplacementIsWithinTwoQuanta", testBoundaryDisplacementIsWithinTwoQuanta},
        {"testValidatorTimingOnGlyphDenseInput", testValidatorTimingOnGlyphDenseInput},
    });
}
