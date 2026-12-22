//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include <numbers>

#include <memory>
#include <string>
#include <vector>

#include "Path/PathGeometry.h"
#include "Path/PathStroke.h"


namespace ipr::path {

/// CPU materialization format. The Metal upload adapter verifies its layout against the shader
/// representation; geometry preparation itself does not include platform or shader headers.
struct alignas(8) PathSegmentPoint {
    float x;
    float y;
};

struct PathSegment {
    PathSegmentPoint a;
    PathSegmentPoint b;
    uint32_t set;
    uint32_t padding;
};

enum class FieldSet : uint32_t {
    Union = 0,
    Fill = 1,
    Stroke = 2,
};

enum class FillRule {
    NonZero,
    EvenOdd,
};

/// Tolerances of the preparation, in raster pixels.
struct PreparationPolicy {
    /// Fill flattening chord sagitta `s_f`.
    double fillSagitta = 1.0 / 128.0;
    /// Fill flattening turning bound `α` (radians): bounds the polygon normal's direction error.
    double fillMaxTurning = std::numbers::pi / 180.0;
    /// Stroke sagitta `s_s` for offset chords, fold arcs and round arcs.
    double strokeSagitta = 1.0 / 128.0;
    /// Grid refinements the repair loop may apply.
    int maxRefinements = 3;
};

/// What a topology must contain.
struct TopologyRequest {
    bool fill = true;
    FillRule fillRule = FillRule::NonZero;
    bool stroke = false;
    StrokeStyle strokeStyle;  // width in points; scaled by `renderScale` during preparation
    /// The union of fill and stroke (SDG mode).
    bool unionSet = true;
    /// Fill and stroke as separate sets (coverage mode).
    bool separateSets = false;
};

/// Origin-independent prepared polygons in path-local raster pixels on one shared grid. Every set
/// is a valid polygon set (winding 0 or 1 on every face).
struct PathTopology {
    bool ok = false;
    std::string diagnostic;
    Quantizer quantizer;
    Clipper2Lib::Paths64 fill;
    Clipper2Lib::Paths64 stroke;
    Clipper2Lib::Paths64 unionSet;
    /// Bounding box of all sets, in pixels (path-local).
    Vec2 boundsMin;
    Vec2 boundsMax;
    bool empty = true;
    /// Design tolerance of the prepared boundary relative to the exact path, in pixels: flattening
    /// or stroke sagitta plus two quanta per boolean stage. Documented, not certified per input.
    double geometryTolerancePixels = 0.0;
    /// Number of boolean stages the union set went through (1 for fill or stroke alone, 2 for both).
    int booleanStages = 0;
};

/// Flattened, implicitly closed polygons of every subpath (fill semantics), in the path's units.
std::vector<std::vector<Vec2>> flattenForFill(const Data &path, const FlattenPolicy &policy);

/// Prepares a path (in points) at `renderScale` pixels per point.
std::shared_ptr<PathTopology> prepareTopology(const Data &path, double renderScale, const TopologyRequest &request,
                                              const PreparationPolicy &policy);

/// Origin-dependent float materialisation of a topology for the kernel: coordinates relative to
/// `originPixels` (path-local pixels of the raster's top-left corner).
struct PathSegmentBuffer {
    std::vector<PathSegment> segments;
    /// Maximum Euclidean endpoint rounding bound, in raster pixels.
    double storageErrorPixels = 0.0;
    /// Bounding box in raster pixels (relative to the origin).
    Vec2 boundsMin;
    Vec2 boundsMax;
};

/// `sdg` selects the union set tagged `FieldSet::Union`; otherwise fill and stroke are
/// tagged `FieldSet::Fill` / `FieldSet::Stroke`.
PathSegmentBuffer materializeSegments(const PathTopology &topology, Vec2 originPixels, bool sdg);

}  // namespace ipr::path
