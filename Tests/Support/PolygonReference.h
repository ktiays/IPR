//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

//
//  Test-only polygon references: brute-force validity, double-precision winding, random
//  polygon generators, and exact-intersection bookkeeping for the Clipper2 rounding model.
//  Written independently of Source/Core/Path so the two implementations cross-check.
//

#pragma once

#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "clipper2/clipper.h"

namespace iprtest {

using Clipper2Lib::Path64;
using Clipper2Lib::Paths64;
using Clipper2Lib::Point64;

struct BruteValidity {
    bool valid = true;
    std::string reason;
    int minWinding = 0;
    int maxWinding = 0;
};

/// O(n²) validity in double precision: segment crossings and collinear overlaps by pair tests, then
/// the winding at `m ± delta·n` for every edge midpoint with `delta` relative to the bounding box.
/// Independent of the production validator (no R-tree, no symbolic perturbation, no splitting).
BruteValidity bruteForceValidity(const Paths64 &paths, double deltaFraction = 1e-7);

/// Rightward-ray winding at a double point (half-open rule, upward edge +1).
int windingAt(const Paths64 &paths, double x, double y);

/// Axis-aligned rectangle, counter-clockwise (positive signed area) unless `reversed`.
Path64 rectangle(int64_t x0, int64_t y0, int64_t x1, int64_t y1, bool reversed = false);

/// Star-shaped polygon around `center` with radii in `[rMin, rMax]`; simple by construction.
Path64 randomStar(std::mt19937_64 &rng, double cx, double cy, double rMin, double rMax, int vertexCount);

/// Random points joined in order: a heavily self-intersecting contour.
Path64 randomWalk(std::mt19937_64 &rng, double cx, double cy, double radius, int vertexCount);

/// Every proper intersection point of two input edges, in double precision.
std::vector<std::pair<double, double>> exactEdgeIntersections(const Paths64 &inputs);

/// Distance in integer units from every output vertex that is not an input vertex to the nearest
/// exact intersection point or input vertex. Returns the maximum; `count` receives the number of
/// vertices examined.
double maxRoundingDisplacement(const Paths64 &inputs, const Paths64 &outputs, size_t &count);

}  // namespace iprtest

namespace iprtest {

/// Maximum over output vertices of the distance to the nearest input edge (the exact union
/// boundary is a subset of the input edges), in integer units.
double maxDistanceToInputEdges(const Paths64 &inputs, const Paths64 &outputs);

/// For two crossing edges (given as path/vertex indices), the distance from their intersection
/// point to the nearest of the four endpoints: the "depth" of the crossing.
double crossingDepth(const Paths64 &paths, size_t pathA, size_t vertexA, size_t pathB, size_t vertexB);

}  // namespace iprtest
