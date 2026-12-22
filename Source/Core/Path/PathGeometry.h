//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <cmath>
#include <numbers>
#include <cstdint>
#include <string>
#include <vector>

#include "clipper2/clipper.h"

namespace ipr::path {

// MARK: - Vectors and cubics

struct Vec2 {
    double x = 0.0;
    double y = 0.0;

    Vec2() = default;
    Vec2(double x_, double y_) : x(x_), y(y_) {}

    Vec2 operator+(Vec2 o) const { return { x + o.x, y + o.y }; }
    Vec2 operator-(Vec2 o) const { return { x - o.x, y - o.y }; }
    Vec2 operator*(double s) const { return { x * s, y * s }; }
    Vec2 operator/(double s) const { return { x / s, y / s }; }
    Vec2 operator-() const { return { -x, -y }; }
    bool operator==(Vec2 o) const { return x == o.x && y == o.y; }
    bool operator!=(Vec2 o) const { return !(*this == o); }

    double dot(Vec2 o) const { return x * o.x + y * o.y; }
    double cross(Vec2 o) const { return x * o.y - y * o.x; }
    double length() const { return std::hypot(x, y); }
    double lengthSquared() const { return x * x + y * y; }
    /// Left normal (rotation by +90°).
    Vec2 perp() const { return { -y, x }; }
    Vec2 normalized() const {
        const double len = length();
        return len > 0.0 ? Vec2(x / len, y / len) : Vec2(0.0, 0.0);
    }
};

inline Vec2 operator*(double s, Vec2 v) {
    return v * s;
}

/// A cubic Bézier segment. Lines and quadratics are represented as degree-elevated cubics.
struct Cubic {
    Vec2 p[4];

    static Cubic line(Vec2 a, Vec2 b);
    static Cubic quadratic(Vec2 a, Vec2 c, Vec2 b);

    Vec2 at(double t) const;
    /// First derivative with respect to `t`.
    Vec2 derivative(double t) const;
    Vec2 secondDerivative(double t) const;
    /// The sub-curve on `[t0, t1]`, reparametrised to `[0, 1]`.
    void split(double t, Cubic &left, Cubic &right) const;
    /// Control-point hull is within `epsilon` of a single point.
    bool isDegenerate(double epsilon) const;
    /// Bound on the distance between the curve and its chord under parameter-linear interpolation:
    /// (3/4)·max(|p0 − 2p1 + p2|, |p1 − 2p2 + p3|).
    double flatnessBound() const;
    /// Bound on the total turning of the tangent: the turning of the control polygon.
    double turningBound() const;
};

// MARK: - Path storage

enum class Verb : uint8_t {
    Move,
    Line,
    Quad,
    Cubic,
    Close,
};

/// Verb stream with the points each verb consumes: Move 1, Line 1, Quad 2, Cubic 3, Close 0.
struct Data {
    std::vector<Verb> verbs;
    std::vector<Vec2> points;

    bool operator==(const Data &) const = default;
    bool empty() const { return verbs.empty(); }
    void moveTo(Vec2 p);
    void lineTo(Vec2 p);
    void quadTo(Vec2 c, Vec2 p);
    void cubicTo(Vec2 c1, Vec2 c2, Vec2 p);
    void close();
    void append(const Data &other);
    void transform(double a, double b, double c, double d, double tx, double ty);
    /// Control-point hull; `false` when there are no points.
    bool boundingBox(Vec2 &minOut, Vec2 &maxOut) const;
};

/// A subpath as cubic segments. Zero-length segments are dropped. A closed subpath whose last point
/// differs from its start gets an explicit closing line.
struct Subpath {
    Vec2 start;
    std::vector<Cubic> segments;
    bool closed = false;
    /// A zero-length segment was dropped: a lone dot for round and square caps.
    bool hadZeroLengthSegment = false;
};

std::vector<Subpath> subpathsOf(const Data &data);

// MARK: - Tangent direction

/// The tangent direction of a cubic as a polynomial vector `G(t)` whose direction equals the unit
/// tangent wherever `G ≠ 0`. `G` is the hodograph with vanishing leading or trailing factors of `t`
/// or `(1 − t)` removed, so a coincident control point at an end does not read as a cusp.
/// `degree` is 0, 1 or 2; `g[0..degree]` are Bernstein coefficients.
struct DirectionGenerator {
    int degree = 2;
    Vec2 g[3];

    static DirectionGenerator of(const Cubic &c);
    Vec2 at(double t) const;
    Vec2 derivative(double t) const;
    Vec2 secondDerivative() const;
    /// Lower bound on |G| over `[0, 1]` from the convex hull of the Bernstein coefficients; zero when
    /// the origin lies in the hull.
    double minimumMagnitude() const;
    /// Upper bounds on |G'| and |G''| over `[0, 1]`.
    double maximumDerivative() const;
    double maximumSecondDerivative() const;
    /// Parameters in (0, 1) where `G = 0`: genuine cusps.
    std::vector<double> zeros() const;
};

/// Unit tangent at `t`, using the direction generator so ends with coincident control points get
/// their geometric tangent. Zero only for a fully degenerate cubic.
Vec2 unitTangent(const Cubic &c, double t);

// MARK: - Flattening

struct FlattenPolicy {
    /// Maximum chord sagitta.
    double sagitta = 1.0 / 128.0;
    /// Maximum turning of the tangent per chord, radians.
    double maxTurning = std::numbers::pi / 180.0;
};

/// Appends the polyline vertices after the first point of `c` (the caller has already emitted
/// `c.p[0]`).
void flatten(const Cubic &c, const FlattenPolicy &policy, std::vector<Vec2> &out);

// MARK: - Quantisation and booleans

/// Maps double coordinates to Clipper2's integer grid.
struct Quantizer {
    /// Grid units per coordinate unit.
    double scale = 1.0;

    /// Clipper2's numerical envelope: intersection accuracy degrades beyond about 1e15.
    static constexpr double kCoordinateEnvelope = 1.0e15;

    /// Scale for a quantum of `tolerance / 16`. Returns false when `maxAbsCoordinate` would leave the
    /// envelope at that scale.
    static bool forTolerance(double tolerance, double maxAbsCoordinate, Quantizer &out);
    /// A quantum in coordinate units.
    double quantum() const { return 1.0 / scale; }
    /// Whether every coordinate up to `maxAbsCoordinate` stays inside the envelope.
    bool covers(double maxAbsCoordinate) const { return maxAbsCoordinate * scale <= kCoordinateEnvelope; }

    Clipper2Lib::Point64 toGrid(Vec2 p) const;
    Clipper2Lib::Path64 toGrid(const std::vector<Vec2> &polygon) const;
    Clipper2Lib::Paths64 toGrid(const std::vector<std::vector<Vec2>> &polygons) const;
    Vec2 fromGrid(Clipper2Lib::Point64 p) const;
};

enum class BooleanOperation {
    Union,
    Intersection,
    Difference,
    SymmetricDifference,
};

/// A validated polygon set on Clipper2's grid.
struct GridPolygons {
    Clipper2Lib::Paths64 paths;
    Quantizer quantizer;
};

struct BooleanReport {
    bool ok = false;
    std::string diagnostic;
    /// The quantisation grid could not cover the coordinates at the required precision.
    bool exceededCoordinateEnvelope = false;
    /// Number of times the grid was refined (by 4) before a valid result was found.
    int refinements = 0;
    /// Whether the valid result needed a second union pass.
    bool reunioned = false;
};

/// Boolean operation with validity and repair: quantise, run Clipper2, check exact validity; on
/// failure union the result once more; if still invalid refine the grid by 4 and repeat, up to
/// `maxRefinements`. `subjects` and `clips` are double polygons; for `Union` and
/// `SymmetricDifference` with an empty clip set the subjects alone are combined.
GridPolygons booleanWithRepair(BooleanOperation op,
                               const std::vector<std::vector<Vec2>> &subjects,
                               const std::vector<std::vector<Vec2>> &clips,
                               Clipper2Lib::FillRule fillRule,
                               const Quantizer &quantizer,
                               int maxRefinements,
                               BooleanReport &report);

/// Same repair loop for inputs already on the grid (a second stage over validated polygons).
GridPolygons booleanWithRepair(BooleanOperation op,
                               const GridPolygons &subjects,
                               const GridPolygons &clips,
                               Clipper2Lib::FillRule fillRule,
                               int maxRefinements,
                               BooleanReport &report);

}  // namespace ipr::path
