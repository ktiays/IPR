//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Path/PathGeometry.h"

#include <algorithm>
#include <limits>

#include "Path/PathValidity.h"

namespace ipr::path {

// MARK: - Cubic

Cubic Cubic::line(Vec2 a, Vec2 b) {
    Cubic c;
    c.p[0] = a;
    c.p[1] = a + (b - a) / 3.0;
    c.p[2] = a + (b - a) * (2.0 / 3.0);
    c.p[3] = b;
    return c;
}

Cubic Cubic::quadratic(Vec2 a, Vec2 ctrl, Vec2 b) {
    Cubic c;
    c.p[0] = a;
    c.p[1] = a + (ctrl - a) * (2.0 / 3.0);
    c.p[2] = b + (ctrl - b) * (2.0 / 3.0);
    c.p[3] = b;
    return c;
}

Vec2 Cubic::at(double t) const {
    const double u = 1.0 - t;
    return p[0] * (u * u * u) + p[1] * (3.0 * u * u * t) + p[2] * (3.0 * u * t * t) + p[3] * (t * t * t);
}

Vec2 Cubic::derivative(double t) const {
    const double u = 1.0 - t;
    return (p[1] - p[0]) * (3.0 * u * u) + (p[2] - p[1]) * (6.0 * u * t) + (p[3] - p[2]) * (3.0 * t * t);
}

Vec2 Cubic::secondDerivative(double t) const {
    const Vec2 d0 = p[0] - p[1] * 2.0 + p[2];
    const Vec2 d1 = p[1] - p[2] * 2.0 + p[3];
    return (d0 * (1.0 - t) + d1 * t) * 6.0;
}

void Cubic::split(double t, Cubic &left, Cubic &right) const {
    const Vec2 p01 = p[0] + (p[1] - p[0]) * t;
    const Vec2 p12 = p[1] + (p[2] - p[1]) * t;
    const Vec2 p23 = p[2] + (p[3] - p[2]) * t;
    const Vec2 p012 = p01 + (p12 - p01) * t;
    const Vec2 p123 = p12 + (p23 - p12) * t;
    const Vec2 mid = p012 + (p123 - p012) * t;
    left.p[0] = p[0];
    left.p[1] = p01;
    left.p[2] = p012;
    left.p[3] = mid;
    right.p[0] = mid;
    right.p[1] = p123;
    right.p[2] = p23;
    right.p[3] = p[3];
}

bool Cubic::isDegenerate(double epsilon) const {
    for (int i = 1; i < 4; ++i) {
        if ((p[i] - p[0]).length() > epsilon) {
            return false;
        }
    }
    return true;
}

double Cubic::flatnessBound() const {
    const Vec2 d0 = p[0] - p[1] * 2.0 + p[2];
    const Vec2 d1 = p[1] - p[2] * 2.0 + p[3];
    return 0.75 * std::max(d0.length(), d1.length());
}

double Cubic::turningBound() const {
    Vec2 legs[3] = { p[1] - p[0], p[2] - p[1], p[3] - p[2] };
    double total = 0.0;
    Vec2 previous;
    bool havePrevious = false;
    for (const Vec2 &leg : legs) {
        if (leg.lengthSquared() == 0.0) {
            continue;
        }
        if (havePrevious) {
            total += std::fabs(std::atan2(previous.cross(leg), previous.dot(leg)));
        }
        previous = leg;
        havePrevious = true;
    }
    return total;
}

// MARK: - Data

void Data::moveTo(Vec2 p) {
    verbs.push_back(Verb::Move);
    points.push_back(p);
}

void Data::lineTo(Vec2 p) {
    verbs.push_back(Verb::Line);
    points.push_back(p);
}

void Data::quadTo(Vec2 c, Vec2 p) {
    verbs.push_back(Verb::Quad);
    points.push_back(c);
    points.push_back(p);
}

void Data::cubicTo(Vec2 c1, Vec2 c2, Vec2 p) {
    verbs.push_back(Verb::Cubic);
    points.push_back(c1);
    points.push_back(c2);
    points.push_back(p);
}

void Data::close() {
    verbs.push_back(Verb::Close);
}

void Data::append(const Data &other) {
    verbs.insert(verbs.end(), other.verbs.begin(), other.verbs.end());
    points.insert(points.end(), other.points.begin(), other.points.end());
}

void Data::transform(double a, double b, double c, double d, double tx, double ty) {
    for (Vec2 &p : points) {
        p = { a * p.x + c * p.y + tx, b * p.x + d * p.y + ty };
    }
}

bool Data::boundingBox(Vec2 &minOut, Vec2 &maxOut) const {
    if (points.empty()) {
        return false;
    }
    minOut = maxOut = points[0];
    for (const Vec2 &p : points) {
        minOut.x = std::min(minOut.x, p.x);
        minOut.y = std::min(minOut.y, p.y);
        maxOut.x = std::max(maxOut.x, p.x);
        maxOut.y = std::max(maxOut.y, p.y);
    }
    return true;
}

std::vector<Subpath> subpathsOf(const Data &data) {
    std::vector<Subpath> result;
    Subpath current;
    bool open = false;
    Vec2 pen;
    size_t pi = 0;
    auto flush = [&](bool closed) {
        if (!open) {
            return;
        }
        current.closed = closed;
        if (closed && !current.segments.empty()) {
            const Vec2 end = current.segments.back().p[3];
            if (end != current.start) {
                current.segments.push_back(Cubic::line(end, current.start));
            }
        }
        result.push_back(current);
        current = Subpath();
        open = false;
    };
    auto add = [&](const Cubic &c) {
        if (c.isDegenerate(0.0)) {
            current.hadZeroLengthSegment = true;
            return;
        }
        current.segments.push_back(c);
    };
    for (Verb verb : data.verbs) {
        switch (verb) {
            case Verb::Move:
                flush(false);
                pen = data.points[pi++];
                current.start = pen;
                open = true;
                break;
            case Verb::Line: {
                if (!open) {
                    current.start = pen;
                    open = true;
                }
                const Vec2 p = data.points[pi++];
                add(Cubic::line(pen, p));
                pen = p;
                break;
            }
            case Verb::Quad: {
                if (!open) {
                    current.start = pen;
                    open = true;
                }
                const Vec2 c = data.points[pi++];
                const Vec2 p = data.points[pi++];
                add(Cubic::quadratic(pen, c, p));
                pen = p;
                break;
            }
            case Verb::Cubic: {
                if (!open) {
                    current.start = pen;
                    open = true;
                }
                const Vec2 c1 = data.points[pi++];
                const Vec2 c2 = data.points[pi++];
                const Vec2 p = data.points[pi++];
                Cubic c;
                c.p[0] = pen;
                c.p[1] = c1;
                c.p[2] = c2;
                c.p[3] = p;
                add(c);
                pen = p;
                break;
            }
            case Verb::Close:
                if (open) {
                    pen = current.start;
                    flush(true);
                }
                break;
        }
    }
    flush(false);
    return result;
}

// MARK: - Direction generator

DirectionGenerator DirectionGenerator::of(const Cubic &c) {
    const Vec2 a = c.p[1] - c.p[0];
    const Vec2 b = c.p[2] - c.p[1];
    const Vec2 cc = c.p[3] - c.p[2];
    const bool aZero = a.lengthSquared() == 0.0;
    const bool bZero = b.lengthSquared() == 0.0;
    const bool cZero = cc.lengthSquared() == 0.0;
    DirectionGenerator g;
    if (aZero && cZero) {
        // Q = 2t(1−t)·b
        g.degree = 0;
        g.g[0] = b * 2.0;
    } else if (aZero && bZero) {
        // Q = t²·c
        g.degree = 0;
        g.g[0] = cc;
    } else if (bZero && cZero) {
        // Q = (1−t)²·a
        g.degree = 0;
        g.g[0] = a;
    } else if (aZero) {
        // Q = t·[(1−t)·2b + t·c]
        g.degree = 1;
        g.g[0] = b * 2.0;
        g.g[1] = cc;
    } else if (cZero) {
        // Q = (1−t)·[(1−t)·a + t·2b]
        g.degree = 1;
        g.g[0] = a;
        g.g[1] = b * 2.0;
    } else {
        g.degree = 2;
        g.g[0] = a;
        g.g[1] = b;
        g.g[2] = cc;
    }
    return g;
}

Vec2 DirectionGenerator::at(double t) const {
    const double u = 1.0 - t;
    switch (degree) {
        case 0: return g[0];
        case 1: return g[0] * u + g[1] * t;
        default: return g[0] * (u * u) + g[1] * (2.0 * u * t) + g[2] * (t * t);
    }
}

Vec2 DirectionGenerator::derivative(double t) const {
    switch (degree) {
        case 0: return { 0.0, 0.0 };
        case 1: return g[1] - g[0];
        default: return ((g[1] - g[0]) * (1.0 - t) + (g[2] - g[1]) * t) * 2.0;
    }
}

Vec2 DirectionGenerator::secondDerivative() const {
    if (degree < 2) {
        return { 0.0, 0.0 };
    }
    return (g[0] - g[1] * 2.0 + g[2]) * 2.0;
}

namespace {

double distanceToSegment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 d = b - a;
    const double len2 = d.lengthSquared();
    double t = len2 > 0.0 ? (p - a).dot(d) / len2 : 0.0;
    t = std::clamp(t, 0.0, 1.0);
    return (p - (a + d * t)).length();
}

}  // namespace

double DirectionGenerator::minimumMagnitude() const {
    const Vec2 origin;
    switch (degree) {
        case 0:
            return g[0].length();
        case 1:
            return distanceToSegment(origin, g[0], g[1]);
        default: {
            // Inside the triangle → zero; else distance to the nearest side.
            const double s1 = (g[1] - g[0]).cross(origin - g[0]);
            const double s2 = (g[2] - g[1]).cross(origin - g[1]);
            const double s3 = (g[0] - g[2]).cross(origin - g[2]);
            // Strictly inside a non-degenerate triangle → zero. A degenerate (collinear) hull is a
            // segment, handled by the side distances below.
            const bool strictlyPositive = s1 > 0 && s2 > 0 && s3 > 0;
            const bool strictlyNegative = s1 < 0 && s2 < 0 && s3 < 0;
            if (strictlyPositive || strictlyNegative) {
                return 0.0;
            }
            return std::min({ distanceToSegment(origin, g[0], g[1]), distanceToSegment(origin, g[1], g[2]),
                              distanceToSegment(origin, g[2], g[0]) });
        }
    }
}

double DirectionGenerator::maximumDerivative() const {
    switch (degree) {
        case 0: return 0.0;
        case 1: return (g[1] - g[0]).length();
        default: return 2.0 * std::max((g[1] - g[0]).length(), (g[2] - g[1]).length());
    }
}

double DirectionGenerator::maximumSecondDerivative() const {
    return secondDerivative().length();
}

std::vector<double> DirectionGenerator::zeros() const {
    std::vector<double> result;
    double scale = 0.0;
    for (int i = 0; i <= degree; ++i) {
        scale = std::max(scale, g[i].length());
    }
    if (scale == 0.0) {
        return result;
    }
    const double eps = scale * 1e-12;
    auto consider = [&](double t) {
        if (t > 0.0 && t < 1.0 && at(t).length() <= eps) {
            result.push_back(t);
        }
    };
    if (degree == 1) {
        // (1−t)·g0 + t·g1 = 0 on each axis.
        for (int axis = 0; axis < 2; ++axis) {
            const double g0 = axis == 0 ? g[0].x : g[0].y;
            const double g1 = axis == 0 ? g[1].x : g[1].y;
            if (g0 != g1) {
                consider(g0 / (g0 - g1));
            }
        }
    } else if (degree == 2) {
        // Power basis: (g0 − 2g1 + g2) t² + 2(g1 − g0) t + g0 = 0 on each axis.
        for (int axis = 0; axis < 2; ++axis) {
            const double c0 = axis == 0 ? g[0].x : g[0].y;
            const double c1 = axis == 0 ? g[1].x : g[1].y;
            const double c2 = axis == 0 ? g[2].x : g[2].y;
            const double qa = c0 - 2.0 * c1 + c2;
            const double qb = 2.0 * (c1 - c0);
            const double qc = c0;
            if (std::fabs(qa) <= eps * 1e-3) {
                if (qb != 0.0) {
                    consider(-qc / qb);
                }
                continue;
            }
            const double disc = qb * qb - 4.0 * qa * qc;
            if (disc < 0.0) {
                continue;
            }
            const double root = std::sqrt(disc);
            consider((-qb + root) / (2.0 * qa));
            consider((-qb - root) / (2.0 * qa));
        }
    }
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end(), [](double a, double b) { return std::fabs(a - b) < 1e-9; }), result.end());
    return result;
}

Vec2 unitTangent(const Cubic &c, double t) {
    return DirectionGenerator::of(c).at(t).normalized();
}

// MARK: - Flattening

namespace {

void flattenRecursive(const Cubic &c, const FlattenPolicy &policy, std::vector<Vec2> &out, int depth) {
    if (depth >= 24 || (c.flatnessBound() <= policy.sagitta && c.turningBound() <= policy.maxTurning)) {
        out.push_back(c.p[3]);
        return;
    }
    Cubic left, right;
    c.split(0.5, left, right);
    flattenRecursive(left, policy, out, depth + 1);
    flattenRecursive(right, policy, out, depth + 1);
}

}  // namespace

void flatten(const Cubic &c, const FlattenPolicy &policy, std::vector<Vec2> &out) {
    flattenRecursive(c, policy, out, 0);
}

// MARK: - Quantiser

bool Quantizer::forTolerance(double tolerance, double maxAbsCoordinate, Quantizer &out) {
    if (!(tolerance > 0.0) || !std::isfinite(tolerance) || !std::isfinite(maxAbsCoordinate)) {
        return false;
    }
    out.scale = 16.0 / tolerance;
    return out.covers(maxAbsCoordinate);
}

Clipper2Lib::Point64 Quantizer::toGrid(Vec2 p) const {
    return Clipper2Lib::Point64((int64_t)std::llround(p.x * scale), (int64_t)std::llround(p.y * scale));
}

Clipper2Lib::Path64 Quantizer::toGrid(const std::vector<Vec2> &polygon) const {
    Clipper2Lib::Path64 path;
    path.reserve(polygon.size());
    for (const Vec2 &p : polygon) {
        path.push_back(toGrid(p));
    }
    return path;
}

Clipper2Lib::Paths64 Quantizer::toGrid(const std::vector<std::vector<Vec2>> &polygons) const {
    Clipper2Lib::Paths64 paths;
    paths.reserve(polygons.size());
    for (const auto &polygon : polygons) {
        paths.push_back(toGrid(polygon));
    }
    return paths;
}

Vec2 Quantizer::fromGrid(Clipper2Lib::Point64 p) const {
    return { (double)p.x / scale, (double)p.y / scale };
}

// MARK: - Booleans with repair

namespace {

Clipper2Lib::Paths64 runBoolean(BooleanOperation op, const Clipper2Lib::Paths64 &subjects,
                                const Clipper2Lib::Paths64 &clips, Clipper2Lib::FillRule fillRule) {
    using namespace Clipper2Lib;
    switch (op) {
        case BooleanOperation::Union:
            return clips.empty() ? Union(subjects, fillRule) : Union(subjects, clips, fillRule);
        case BooleanOperation::Intersection:
            return Intersect(subjects, clips, fillRule);
        case BooleanOperation::Difference:
            return Difference(subjects, clips, fillRule);
        case BooleanOperation::SymmetricDifference:
            return Xor(subjects, clips, fillRule);
    }
    return {};
}

Clipper2Lib::Paths64 scaledBy(const Clipper2Lib::Paths64 &paths, int64_t factor) {
    Clipper2Lib::Paths64 out;
    out.reserve(paths.size());
    for (const auto &path : paths) {
        Clipper2Lib::Path64 q;
        q.reserve(path.size());
        for (const auto &p : path) {
            q.push_back(Clipper2Lib::Point64(p.x * factor, p.y * factor));
        }
        out.push_back(std::move(q));
    }
    return out;
}

const char *failureName(polygon::ValidityFailure f) {
    switch (f) {
        case polygon::ValidityFailure::None: return "none";
        case polygon::ValidityFailure::CoordinateRange: return "coordinate range";
        case polygon::ValidityFailure::ProperCrossing: return "proper crossing";
        case polygon::ValidityFailure::CollinearOverlap: return "collinear overlap";
        case polygon::ValidityFailure::WindingOutOfRange: return "winding out of range";
    }
    return "unknown";
}

/// The shared loop. `produce(factor)` returns the operands at grid scale × factor.
template <typename Produce>
GridPolygons repairLoop(BooleanOperation op, Clipper2Lib::FillRule fillRule, const Quantizer &base,
                        double maxAbsCoordinate, int maxRefinements, Produce produce, BooleanReport &report) {
    GridPolygons result;
    int64_t factor = 1;
    polygon::ValidityFailure last = polygon::ValidityFailure::None;
    for (int refinement = 0; refinement <= maxRefinements; ++refinement) {
        Quantizer quantizer = base;
        quantizer.scale = base.scale * (double)factor;
        if (!quantizer.covers(maxAbsCoordinate)) {
            report.diagnostic = std::string("grid refinement left the coordinate envelope after: ") + failureName(last);
            report.exceededCoordinateEnvelope = true;
            report.ok = false;
            return result;
        }
        Clipper2Lib::Paths64 subjects, clips;
        produce(factor, subjects, clips);
        Clipper2Lib::Paths64 out = runBoolean(op, subjects, clips, fillRule);
        polygon::ValidityReport check = polygon::validatePolygons(out);
        if (check.valid()) {
            result.paths = std::move(out);
            result.quantizer = quantizer;
            report.ok = true;
            report.refinements = refinement;
            return result;
        }
        last = check.failure;
        Clipper2Lib::Paths64 again = Clipper2Lib::Union(out, Clipper2Lib::FillRule::NonZero);
        polygon::ValidityReport check2 = polygon::validatePolygons(again);
        if (check2.valid()) {
            result.paths = std::move(again);
            result.quantizer = quantizer;
            report.ok = true;
            report.refinements = refinement;
            report.reunioned = true;
            return result;
        }
        last = check2.failure;
        factor *= 4;
    }
    report.ok = false;
    report.diagnostic = std::string("boolean result is not a valid polygon set after repair: ") + failureName(last);
    return result;
}

double maxAbs(const std::vector<std::vector<Vec2>> &polygons) {
    double m = 0.0;
    for (const auto &polygon : polygons) {
        for (const Vec2 &p : polygon) {
            m = std::max({ m, std::fabs(p.x), std::fabs(p.y) });
        }
    }
    return m;
}

double maxAbs(const Clipper2Lib::Paths64 &paths, const Quantizer &q) {
    double m = 0.0;
    for (const auto &path : paths) {
        for (const auto &p : path) {
            m = std::max({ m, std::fabs((double)p.x), std::fabs((double)p.y) });
        }
    }
    return m / q.scale;
}

}  // namespace

GridPolygons booleanWithRepair(BooleanOperation op,
                               const std::vector<std::vector<Vec2>> &subjects,
                               const std::vector<std::vector<Vec2>> &clips,
                               Clipper2Lib::FillRule fillRule,
                               const Quantizer &quantizer,
                               int maxRefinements,
                               BooleanReport &report) {
    const double extent = std::max(maxAbs(subjects), maxAbs(clips));
    return repairLoop(op, fillRule, quantizer, extent, maxRefinements,
                      [&](int64_t factor, Clipper2Lib::Paths64 &s, Clipper2Lib::Paths64 &c) {
                          Quantizer q = quantizer;
                          q.scale = quantizer.scale * (double)factor;
                          s = q.toGrid(subjects);
                          c = q.toGrid(clips);
                      },
                      report);
}

GridPolygons booleanWithRepair(BooleanOperation op,
                               const GridPolygons &subjects,
                               const GridPolygons &clips,
                               Clipper2Lib::FillRule fillRule,
                               int maxRefinements,
                               BooleanReport &report) {
    // Operands must share a grid; bring the clips onto the subjects' grid if needed (exact only
    // when the ratio is an integer, which the refinement loop guarantees for its own products).
    const Quantizer &base = subjects.quantizer;
    const double ratio = clips.paths.empty() ? 1.0 : base.scale / clips.quantizer.scale;
    const int64_t clipFactor = (int64_t)std::llround(ratio);
    if (!clips.paths.empty() && (clipFactor < 1 || (double)clipFactor != ratio)) {
        report.ok = false;
        report.diagnostic = "boolean operands are on incompatible grids";
        return {};
    }
    const double extent = std::max(maxAbs(subjects.paths, base), clips.paths.empty() ? 0.0 : maxAbs(clips.paths, clips.quantizer));
    return repairLoop(op, fillRule, base, extent, maxRefinements,
                      [&](int64_t factor, Clipper2Lib::Paths64 &s, Clipper2Lib::Paths64 &c) {
                          s = scaledBy(subjects.paths, factor);
                          c = clips.paths.empty() ? Clipper2Lib::Paths64() : scaledBy(clips.paths, factor * clipFactor);
                      },
                      report);
}

}  // namespace ipr::path
