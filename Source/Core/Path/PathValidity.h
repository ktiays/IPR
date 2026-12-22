//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <cstddef>
#include <cstdint>

#include "clipper2/clipper.core.h"

namespace ipr::polygon {

/// Why a polygon set was rejected.
enum class ValidityFailure {
    None,
    /// A coordinate magnitude exceeds `kValidityCoordinateLimit`, so the exact predicates could overflow.
    CoordinateRange,
    /// Two edge interiors cross.
    ProperCrossing,
    /// Two collinear edges overlap over a positive length.
    CollinearOverlap,
    /// A face of the arrangement has a winding number outside {0, 1}.
    WindingOutOfRange,
};

struct ValidityReport {
    ValidityFailure failure = ValidityFailure::None;
    /// The offending edges, as (path index, index of the edge's first vertex) in the paths as they
    /// are after T-junction splitting. For `WindingOutOfRange` only the first edge is set.
    size_t pathA = 0;
    size_t vertexA = 0;
    size_t pathB = 0;
    size_t vertexB = 0;
    /// Windings found on the left and right side of edge A (for `WindingOutOfRange`).
    int windingLeft = 0;
    int windingRight = 0;
    /// Vertices inserted to split edges at T-junctions.
    size_t splitCount = 0;
    /// Paths with fewer than three distinct vertices that were removed before checking.
    size_t droppedPathCount = 0;

    bool valid() const {
        return failure == ValidityFailure::None;
    }
};

/// Largest accepted |coordinate|. Coordinates are doubled internally and orientation predicates
/// multiply two differences, which must stay inside 128 bits with margin.
constexpr int64_t kValidityCoordinateLimit = int64_t(1) << 60;

/// Exact validity check for an integer polygon set: the winding number (rightward-ray crossing
/// count, upward edge +1) is 0 or 1 on every face of the edge arrangement.
///
/// The check is exact and assumes nothing about contour simplicity:
///
/// 1. Every pair of edges with overlapping bounding boxes is classified with `int128` orientation
///    predicates. Proper interior crossings and collinear overlaps are failures. A vertex lying in
///    another edge's interior (T-junction) splits that edge at the vertex, so afterwards every edge
///    has uniform winding along each of its sides.
/// 2. For every edge, the winding of all edges (including the edge's own contour) is evaluated at
///    the two symbolically perturbed points `m ± ε·n` beside the edge midpoint, with every tie
///    resolved by the sign of the perturbation. Both values must be 0 or 1. Every bounded face is
///    adjacent to the full length of some edge, so this checks every face.
///
/// `paths` is modified in place: degenerate paths and repeated consecutive vertices are removed and
/// T-junction vertices are inserted. The modified paths are the ones the report refers to.
ValidityReport validatePolygons(Clipper2Lib::Paths64 &paths);

}  // namespace ipr::polygon
