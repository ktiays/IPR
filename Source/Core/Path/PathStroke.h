//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <string>
#include <optional>
#include <vector>

#include "Path/PathGeometry.h"

namespace ipr::path {

enum class LineJoin {
    Miter,
    Bevel,
    Round,
};

enum class LineCap {
    Butt,
    Square,
    Round,
};

struct StrokeStyle {
    double width = 1.0;
    LineJoin join = LineJoin::Miter;
    LineCap cap = LineCap::Butt;
    /// Miter joins whose ratio `1/sin(θ/2)` exceeds this become bevels (SVG semantics).
    double miterLimit = 10.0;
    bool operator==(const StrokeStyle &) const = default;
};

struct StrokeOptions {
    /// Sagitta bound `s_s` for offset-curve chords, fold arcs, and round join/cap arcs.
    double sagitta = 1.0 / 128.0;
    /// Subdivision depth limit per cubic. Hitting it near a non-exact cusp is a failure.
    int maxDepth = 28;
    /// Hard resource limit across all subpaths, including joins and caps.
    size_t maxVertices = 1u << 20;
    /// Shared preparation grid. Standalone callers derive it from the sagitta.
    std::optional<Quantizer> quantizer;
};

/// The stroke region as positively oriented simple polygons whose set union is the pen sweep
/// within `errorBound`. Union them with `booleanWithRepair(Union, NonZero)`.
struct StrokePieces {
    std::vector<std::vector<Vec2>> polygons;
    /// Largest boundary deviation bound actually achieved, in coordinate units.
    double errorBound = 0.0;
    bool ok = true;
    std::string diagnostic;
};

/// The image of the unit square under the bilinear sweep of the normal segment from `[b0, a0]` to
/// `[b1, a1]`, as positively oriented simple polygons: the quad when the map does not fold, else
/// the two halves split along the straight fold line of the parameter square with the conic fold
/// arc polygonised at `sagitta`. Returns false when a mapped half is not simple (subdivide).
bool sweepImagePolygons(Vec2 b0, Vec2 a0, Vec2 b1, Vec2 a1, double sagitta, std::vector<std::vector<Vec2>> &out);

/// Strokes one subpath. Construction (see the design notes in the implementation):
/// - split at corners and at exact cusps; joins use the one-sided limiting tangents;
/// - each smooth cubic is sampled adaptively so parameter-linear interpolation of both offset
///   curves is within `sagitta`, using derivative bounds from the direction generator;
/// - each sample step emits the exact image of the bilinear sweep (quad, or the two fold halves
///   with the conic fold arc polygonised), oriented positively and checked simple;
/// - joins and caps are built from the true tangents.
StrokePieces strokeSubpath(const Subpath &subpath, const StrokeStyle &style, const StrokeOptions &options);

/// Strokes every subpath of `data`, concatenating the pieces.
StrokePieces strokePath(const Data &data, const StrokeStyle &style, const StrokeOptions &options);

}  // namespace ipr::path
