//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Path/Path.h"
#include <cmath>
#include <numbers>
#include <algorithm>

namespace ipr {
using namespace path;
static bool validateGeometry(const Path &path, double tolerance, PathError *error) {
    if (!(tolerance > 0) || !std::isfinite(tolerance)) {
        if (error) {
            *error = {PathErrorCode::InvalidInput, "tolerance must be positive and finite"};
        }
        return false;
    }
    for (const auto &point : path.data().points) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
            if (error) {
                *error = {PathErrorCode::InvalidInput, "path contains a non-finite coordinate"};
            }
            return false;
        }
    }
    return true;
}
std::optional<Rect> Path::boundingBox() const {
    Vec2 lo, hi;
    if (!data_.boundingBox(lo, hi)) {
        return std::nullopt;
    }
    return Rect(lo.x, lo.y, hi.x - lo.x, hi.y - lo.y);
}
void Path::enumerateElements(const std::function<bool(Verb, const Vec2 *, size_t)> &visit) const {
    size_t offset = 0;
    for (Verb verb : data_.verbs) {
        size_t count = 0;
        switch (verb) {
            case Verb::Move:
            case Verb::Line:
                count = 1;
                break;
            case Verb::Quad:
                count = 2;
                break;
            case Verb::Cubic:
                count = 3;
                break;
            case Verb::Close:
                break;
        }
        if (!visit(verb, count ? data_.points.data() + offset : nullptr, count)) {
            return;
        }
        offset += count;
    }
}
Path Path::rectangle(Rect rect) {
    Path path;
    path.moveToPoint(path::Vec2{std::min(rect.origin.x, rect.origin.x + rect.size.width), std::min(rect.origin.y, rect.origin.y + rect.size.height)});
    path.addLineToPoint(path::Vec2{std::max(rect.origin.x, rect.origin.x + rect.size.width), std::min(rect.origin.y, rect.origin.y + rect.size.height)});
    path.addLineToPoint(path::Vec2{std::max(rect.origin.x, rect.origin.x + rect.size.width), std::max(rect.origin.y, rect.origin.y + rect.size.height)});
    path.addLineToPoint(path::Vec2{std::min(rect.origin.x, rect.origin.x + rect.size.width), std::max(rect.origin.y, rect.origin.y + rect.size.height)});
    path.closeSubpath();
    return path;
}

Path Path::ellipse(Rect rect) {
    // Four cubic arcs with the standard control distance.
    const double k = 0.5522847498307936;
    const double cx = (rect.origin.x + rect.size.width * 0.5), cy = (rect.origin.y + rect.size.height * 0.5);
    const double rx = std::abs(rect.size.width) * 0.5, ry = std::abs(rect.size.height) * 0.5;
    Path path;
    path.moveToPoint(path::Vec2{cx + rx, cy});
    path.addCurveToPoint(path::Vec2{cx, cy + ry}, path::Vec2{cx + rx, cy + k * ry}, path::Vec2{cx + k * rx, cy + ry});
    path.addCurveToPoint(path::Vec2{cx - rx, cy}, path::Vec2{cx - k * rx, cy + ry}, path::Vec2{cx - rx, cy + k * ry});
    path.addCurveToPoint(path::Vec2{cx, cy - ry}, path::Vec2{cx - rx, cy - k * ry}, path::Vec2{cx - k * rx, cy - ry});
    path.addCurveToPoint(path::Vec2{cx + rx, cy}, path::Vec2{cx + k * rx, cy - ry}, path::Vec2{cx + rx, cy - k * ry});
    path.closeSubpath();
    return path;
}

Path Path::roundedRectangle(Rect rect, double cornerRadius) {
    const double r = std::max(0.0, std::min((double)cornerRadius, std::min(std::abs(rect.size.width), std::abs(rect.size.height)) * 0.5));
    if (r <= 0.0) {
        return rectangle(rect);
    }
    const double k = 0.5522847498307936 * r;
    const double x0 = std::min(rect.origin.x, rect.origin.x + rect.size.width), x1 = std::max(rect.origin.x, rect.origin.x + rect.size.width);
    const double y0 = std::min(rect.origin.y, rect.origin.y + rect.size.height), y1 = std::max(rect.origin.y, rect.origin.y + rect.size.height);
    Path path;
    path.moveToPoint(path::Vec2{x0 + r, y0});
    path.addLineToPoint(path::Vec2{x1 - r, y0});
    path.addCurveToPoint(path::Vec2{x1, y0 + r}, path::Vec2{x1 - r + k, y0}, path::Vec2{x1, y0 + r - k});
    path.addLineToPoint(path::Vec2{x1, y1 - r});
    path.addCurveToPoint(path::Vec2{x1 - r, y1}, path::Vec2{x1, y1 - r + k}, path::Vec2{x1 - r + k, y1});
    path.addLineToPoint(path::Vec2{x0 + r, y1});
    path.addCurveToPoint(path::Vec2{x0, y1 - r}, path::Vec2{x0 + r - k, y1}, path::Vec2{x0, y1 - r + k});
    path.addLineToPoint(path::Vec2{x0, y0 + r});
    path.addCurveToPoint(path::Vec2{x0 + r, y0}, path::Vec2{x0, y0 + r - k}, path::Vec2{x0 + r - k, y0});
    path.closeSubpath();
    return path;
}

static double pathExtent(const std::vector<std::vector<Vec2>> &polygons) {
    double m = 0.0;
    for (const auto &polygon : polygons) {
        for (const Vec2 &p : polygon) {
            m = std::max({ m, std::fabs(p.x), std::fabs(p.y) });
        }
    }
    return m;
}

/// Builds a polygonal path from a grid polygon set.
static Path pathFromGrid(const GridPolygons &grid) {
    Path path;
    for (const auto &polygon : grid.paths) {
        if (polygon.size() < 3) {
            continue;
        }
        bool first = true;
        for (const auto &p : polygon) {
            const Vec2 v = grid.quantizer.fromGrid(p);
            if (first) {
                path.moveToPoint(v);
                first = false;
            } else {
                path.addLineToPoint(v);
            }
        }
        path.closeSubpath();
    }
    return path;
}

static PathErrorCode errorCodeForReport(const BooleanReport &report) {
    if (report.exceededCoordinateEnvelope) {
        return PathErrorCode::CoordinateRange;
    }
    return PathErrorCode::NoncanonicalResult;
}

/// Flattening policy for a total design tolerance: half goes to the chord sagitta, the rest
/// covers quantisation (a quantum is tolerance/16, two quanta per boolean stage).
static FlattenPolicy fillPolicy(double tolerance) {
    FlattenPolicy policy;
    policy.sagitta = tolerance * 0.5;
    policy.maxTurning = std::numbers::pi / 180.0;
    return policy;
}

std::optional<Path> Path::booleanWithPath(const Path *other, BooleanOperation op, FillRule fillRule, double tolerance, PathError *error) const {
    if (!validateGeometry(*this, tolerance, error) || (other && !validateGeometry(*other, tolerance, error))) {
        return std::nullopt;
    }
    const FlattenPolicy policy = fillPolicy(tolerance);
    const auto subjects = flattenForFill(data_, policy);
    const auto clips = other ? flattenForFill(other->data(), policy) : std::vector<std::vector<Vec2>>();
    Quantizer quantizer;
    if (!Quantizer::forTolerance(tolerance, std::max(pathExtent(subjects), pathExtent(clips)), quantizer)) {
        if (error) {
            *error = PathError{PathErrorCode::CoordinateRange, "coordinates are too large for the tolerance"};
        }
        return std::nullopt;
    }
    const Clipper2Lib::FillRule rule = fillRule == FillRule::EvenOdd ? Clipper2Lib::FillRule::EvenOdd : Clipper2Lib::FillRule::NonZero;
    BooleanReport report;
    GridPolygons result = booleanWithRepair(op, subjects, clips, rule, quantizer, 3, report);
    if (!report.ok) {
        if (error) {
            *error = PathError{errorCodeForReport(report), report.diagnostic};
        }
        return std::nullopt;
    }
    return pathFromGrid(result);
}

std::optional<Path> Path::strokedOutline(const StrokeStyle *style, double tolerance, PathError *error) const {
    if (!validateGeometry(*this, tolerance, error)) {
        return std::nullopt;
    }
    if (!style || !(style->width > 0.0) || !std::isfinite(style->width) || !std::isfinite(style->miterLimit) || !(style->miterLimit >= 1.0)) {
        if (error) {
            *error = PathError{PathErrorCode::InvalidInput, "stroke style needs a positive width and a miter limit of at least 1"};
        }
        return std::nullopt;
    }
    // Select the common grid before constructing shared stroke boundaries.
    Vec2 lo, hi;
    data_.boundingBox(lo, hi);
    const double reach = style->width * std::max(1.0, (double)style->miterLimit);
    const double extent = std::max({ std::fabs(lo.x), std::fabs(lo.y), std::fabs(hi.x), std::fabs(hi.y) }) + reach;
    Quantizer quantizer;
    if (!Quantizer::forTolerance(tolerance, extent, quantizer)) {
        if (error) {
            *error = PathError{PathErrorCode::CoordinateRange, "coordinates are too large for the tolerance"};
        }
        return std::nullopt;
    }
    StrokeOptions options;
    options.sagitta = tolerance * 0.25;
    options.quantizer = quantizer;
    StrokePieces pieces = strokePath(data_, *style, options);
    if (!pieces.ok) {
        if (error) {
            *error = PathError{PathErrorCode::PrecisionUnattainable, pieces.diagnostic};
        }
        return std::nullopt;
    }
    BooleanReport report;
    GridPolygons result = booleanWithRepair(BooleanOperation::Union, pieces.polygons, {}, Clipper2Lib::FillRule::NonZero, quantizer, 3, report);
    if (!report.ok) {
        if (error) {
            *error = PathError{errorCodeForReport(report), report.diagnostic};
        }
        return std::nullopt;
    }
    return pathFromGrid(result);
}


} // namespace ipr
