//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Path/PathTopology.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ipr::path {

namespace {

Clipper2Lib::FillRule clipperRule(FillRule rule) {
    return rule == FillRule::NonZero ? Clipper2Lib::FillRule::NonZero : Clipper2Lib::FillRule::EvenOdd;
}

}  // namespace

std::vector<std::vector<Vec2>> flattenForFill(const Data &path, const FlattenPolicy &flat) {
    std::vector<std::vector<Vec2>> polygons;
    for (const Subpath &subpath : subpathsOf(path)) {
        if (subpath.segments.empty()) {
            continue;
        }
        std::vector<Vec2> polygon = { subpath.segments.front().p[0] };
        for (const Cubic &segment : subpath.segments) {
            flatten(segment, flat, polygon);
        }
        if (polygon.size() >= 3) {
            polygons.push_back(std::move(polygon));
        }
    }
    return polygons;
}

namespace {

std::vector<std::vector<Vec2>> fillPolygons(const Data &pixels, const PreparationPolicy &policy) {
    FlattenPolicy flat;
    flat.sagitta = policy.fillSagitta;
    flat.maxTurning = policy.fillMaxTurning;
    return flattenForFill(pixels, flat);
}

void extendBounds(const Clipper2Lib::Paths64 &paths, const Quantizer &q, Vec2 &lo, Vec2 &hi, bool &any) {
    for (const auto &path : paths) {
        for (const auto &p : path) {
            const Vec2 v = q.fromGrid(p);
            if (!any) {
                lo = hi = v;
                any = true;
            } else {
                lo.x = std::min(lo.x, v.x);
                lo.y = std::min(lo.y, v.y);
                hi.x = std::max(hi.x, v.x);
                hi.y = std::max(hi.y, v.y);
            }
        }
    }
}

}  // namespace

std::shared_ptr<PathTopology> prepareTopology(const Data &path, double renderScale, const TopologyRequest &request,
                                              const PreparationPolicy &policy) {
    auto topology = std::make_shared<PathTopology>();
    if (!(renderScale > 0.0) || !std::isfinite(renderScale)) {
        topology->diagnostic = "render scale must be positive and finite";
        return topology;
    }
    if (!(policy.fillSagitta > 0.0) || !std::isfinite(policy.fillSagitta) ||
        !(policy.strokeSagitta > 0.0) || !std::isfinite(policy.strokeSagitta) ||
        !(policy.fillMaxTurning > 0.0) || !std::isfinite(policy.fillMaxTurning) || policy.maxRefinements < 0) {
        topology->diagnostic = "geometry preparation policy must have finite positive tolerances";
        return topology;
    }
    if (request.stroke && (!std::isfinite(request.strokeStyle.width) || request.strokeStyle.width < 0.0 ||
                           !std::isfinite(request.strokeStyle.miterLimit) || request.strokeStyle.miterLimit < 1.0)) {
        topology->diagnostic = "stroke style needs a finite nonnegative width and a finite miter limit of at least 1";
        return topology;
    }
    for (const Vec2 &p : path.points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
            topology->diagnostic = "path contains a non-finite coordinate";
            return topology;
        }
    }

    Data pixels = path;
    pixels.transform(renderScale, 0.0, 0.0, renderScale, 0.0, 0.0);
    StrokeStyle strokeStyle = request.strokeStyle;
    strokeStyle.width *= renderScale;
    const bool strokes = request.stroke && strokeStyle.width > 0.0;

    Vec2 lo, hi;
    if (!pixels.boundingBox(lo, hi)) {
        topology->ok = true;  // an empty path is a valid empty result
        return topology;
    }
    const double reach = strokes ? strokeStyle.width * std::max(1.0, strokeStyle.miterLimit) : 0.0;
    const double extent = std::max({ std::fabs(lo.x), std::fabs(lo.y), std::fabs(hi.x), std::fabs(hi.y) }) + reach;
    const double tolerance = std::min(policy.fillSagitta, policy.strokeSagitta);
    if (!Quantizer::forTolerance(tolerance, extent, topology->quantizer)) {
        topology->diagnostic = "path coordinates are too large for the tolerance (grid envelope)";
        return topology;
    }
    const Quantizer &q = topology->quantizer;
    double geometryTolerance = 0.0;
    int stages = 0;

    bool haveFill = false, haveStroke = false;
    if (request.fill) {
        const auto polygons = fillPolygons(pixels, policy);
        if (!polygons.empty()) {
            BooleanReport report;
            GridPolygons result = booleanWithRepair(BooleanOperation::Union, polygons, {}, clipperRule(request.fillRule), q, policy.maxRefinements, report);
            if (!report.ok) {
                topology->diagnostic = "fill: " + report.diagnostic;
                return topology;
            }
            // The repair loop may have refined the grid; keep every set on the coarsest grid that
            // satisfies all of them by rescaling later. For simplicity every set records its own
            // quantizer through the shared one: refinements are rare and only the union stage
            // needs a common grid, which it gets by rescaling exactly (integer factors).
            topology->fill = std::move(result.paths);
            if (result.quantizer.scale != q.scale) {
                topology->quantizer = result.quantizer;
            }
            haveFill = !topology->fill.empty();
            geometryTolerance = std::max(geometryTolerance, policy.fillSagitta + 2.0 * topology->quantizer.quantum());
            stages = 1;
        }
    }
    if (strokes) {
        StrokeOptions options;
        options.sagitta = policy.strokeSagitta;
        options.quantizer = topology->quantizer;
        StrokePieces pieces = strokePath(pixels, strokeStyle, options);
        if (!pieces.ok) {
            topology->diagnostic = "stroke: " + pieces.diagnostic;
            return topology;
        }
        if (!pieces.polygons.empty()) {
            BooleanReport report;
            GridPolygons result = booleanWithRepair(BooleanOperation::Union, pieces.polygons, {}, Clipper2Lib::FillRule::NonZero, topology->quantizer, policy.maxRefinements, report);
            if (!report.ok) {
                topology->diagnostic = "stroke: " + report.diagnostic;
                return topology;
            }
            if (result.quantizer.scale != topology->quantizer.scale) {
                // Bring the fill onto the finer grid (exact integer factor).
                const int64_t factor = (int64_t)std::llround(result.quantizer.scale / topology->quantizer.scale);
                for (auto &p : topology->fill) {
                    for (auto &v : p) {
                        v.x *= factor;
                        v.y *= factor;
                    }
                }
                topology->quantizer = result.quantizer;
            }
            topology->stroke = std::move(result.paths);
            haveStroke = !topology->stroke.empty();
            geometryTolerance = std::max(geometryTolerance, 2.0 * pieces.errorBound + 2.0 * topology->quantizer.quantum());
            stages = std::max(stages, 1);
        }
    }

    if (request.unionSet) {
        if (haveFill && haveStroke) {
            GridPolygons a{ topology->fill, topology->quantizer };
            GridPolygons b{ topology->stroke, topology->quantizer };
            BooleanReport report;
            GridPolygons result = booleanWithRepair(BooleanOperation::Union, a, b, Clipper2Lib::FillRule::NonZero, policy.maxRefinements, report);
            if (!report.ok) {
                topology->diagnostic = "union: " + report.diagnostic;
                return topology;
            }
            if (result.quantizer.scale != topology->quantizer.scale) {
                const int64_t factor = (int64_t)std::llround(result.quantizer.scale / topology->quantizer.scale);
                for (auto *set : { &topology->fill, &topology->stroke }) {
                    for (auto &p : *set) {
                        for (auto &v : p) {
                            v.x *= factor;
                            v.y *= factor;
                        }
                    }
                }
                topology->quantizer = result.quantizer;
            }
            topology->unionSet = std::move(result.paths);
            geometryTolerance += 2.0 * topology->quantizer.quantum();
            stages = 2;
        } else if (haveFill) {
            topology->unionSet = topology->fill;
        } else if (haveStroke) {
            topology->unionSet = topology->stroke;
        }
    }
    if (!request.separateSets) {
        if (!request.unionSet) {
            // Nothing requested beyond the sets themselves; keep them.
        }
    }

    bool any = false;
    extendBounds(topology->fill, topology->quantizer, topology->boundsMin, topology->boundsMax, any);
    extendBounds(topology->stroke, topology->quantizer, topology->boundsMin, topology->boundsMax, any);
    extendBounds(topology->unionSet, topology->quantizer, topology->boundsMin, topology->boundsMax, any);
    topology->empty = !any;
    topology->geometryTolerancePixels = geometryTolerance;
    topology->booleanStages = stages;
    topology->ok = true;
    return topology;
}

namespace {

double halfUlp(double v) {
    const float f = (float)std::fabs(v);
    if (!std::isfinite(f)) {
        return INFINITY;
    }
    return (double)(std::nextafter(f, INFINITY) - f) * 0.5;
}

void appendSet(const Clipper2Lib::Paths64 &paths, const Quantizer &q, Vec2 origin, uint32_t set, PathSegmentBuffer &out, bool &any) {
    for (const auto &path : paths) {
        const size_t n = path.size();
        if (n < 3) {
            continue;
        }
        for (size_t i = 0; i < n; ++i) {
            const Vec2 a = q.fromGrid(path[i]) - origin;
            const Vec2 b = q.fromGrid(path[(i + 1) % n]) - origin;
            PathSegment s;
            s.a = {(float)a.x, (float)a.y};
            s.b = {(float)b.x, (float)b.y};
            s.set = set;
            s.padding = 0;
            out.segments.push_back(s);
            const double errorA = std::max(std::hypot(halfUlp(a.x), halfUlp(a.y)),
                                           std::hypot(a.x - s.a.x, a.y - s.a.y));
            const double errorB = std::max(std::hypot(halfUlp(b.x), halfUlp(b.y)),
                                           std::hypot(b.x - s.b.x, b.y - s.b.y));
            out.storageErrorPixels = std::max({ out.storageErrorPixels, errorA, errorB });
            for (const Vec2 &v : { a, b }) {
                if (!any) {
                    out.boundsMin = out.boundsMax = v;
                    any = true;
                } else {
                    out.boundsMin.x = std::min(out.boundsMin.x, v.x);
                    out.boundsMin.y = std::min(out.boundsMin.y, v.y);
                    out.boundsMax.x = std::max(out.boundsMax.x, v.x);
                    out.boundsMax.y = std::max(out.boundsMax.y, v.y);
                }
            }
        }
    }
}

}  // namespace

PathSegmentBuffer materializeSegments(const PathTopology &topology, Vec2 originPixels, bool sdg) {
    PathSegmentBuffer buffer;
    bool any = false;
    if (sdg) {
        appendSet(topology.unionSet, topology.quantizer, originPixels, static_cast<uint32_t>(FieldSet::Union), buffer, any);
    } else {
        appendSet(topology.fill, topology.quantizer, originPixels, static_cast<uint32_t>(FieldSet::Fill), buffer, any);
        appendSet(topology.stroke, topology.quantizer, originPixels, static_cast<uint32_t>(FieldSet::Stroke), buffer, any);
    }
    return buffer;
}

}  // namespace ipr::path
