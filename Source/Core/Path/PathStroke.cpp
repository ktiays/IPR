//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Path/PathStroke.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <deque>
#include <stdexcept>
#include <sstream>
#include <iomanip>
#include <functional>
#include "Path/PathValidity.h"
#include "Path/ExactInt.h"

namespace ipr::path {

namespace {

#if defined(__SIZEOF_INT128__)
using i128 = __int128;
#else
using i128 = ipr::exact::Int128;
#endif

constexpr double kSmoothCross = 1e-9;
constexpr size_t kMaximumStrokeVertices = 1u << 20;

struct StrokeFailure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::string precisionValue(double value) {
    std::ostringstream stream;
    stream << std::setprecision(17) << value;
    return stream.str();
}

size_t vertexCount(const std::vector<std::vector<Vec2>> &pieces) {
    size_t count = 0;
    for (const auto &piece : pieces) {
        count += piece.size();
    }
    return count;
}

void requireVertexBudget(size_t required, size_t limit, double sagitta) {
    if (required > limit) {
        throw StrokeFailure("stroke requires " + std::to_string(required) +
                            " vertices at sagitta " + precisionValue(sagitta) +
                            "; vertex limit is " + std::to_string(limit));
    }
}

double signedArea(const std::vector<Vec2> &poly) {
    double area = 0.0;
    for (size_t i = 0, n = poly.size(); i < n; ++i) {
        area += (poly[i] - poly[0]).cross(poly[(i + 1) % n] - poly[0]);
    }
    return 0.5 * area;
}

void pushPositive(std::vector<std::vector<Vec2>> &out, std::vector<Vec2> poly) {
    // Only exact duplicates are removed; aspect ratio does not imply degeneracy.
    std::vector<Vec2> clean;
    for (const Vec2 &p : poly) {
        if (clean.empty() || clean.back() != p) {
            clean.push_back(p);
        }
    }
    while (clean.size() > 1 && clean.front() == clean.back()) {
        clean.pop_back();
    }
    if (clean.size() < 3) {
        return;
    }
    const double area = signedArea(clean);
    // A floating cancellation is not proof of degeneracy. The shared-grid check
    // below decides whether a zero-area image is actually collinear.
    if (area < 0.0) {
        std::reverse(clean.begin(), clean.end());
    }
    out.push_back(std::move(clean));
}

/// Replaces a sub-grid fold by a convex boundary only after certifying both directed
/// boundary distances against the allocated displacement budget. Convexification
/// only adds area; shared quantised normal boundaries cannot open a seam.
bool boundedFoldHull(Clipper2Lib::Path64 &polygon, double gridBudget) {
    using Clipper2Lib::Point64;
    auto orientation = [](Point64 a, Point64 b, Point64 c) {
        return (i128)(b.x - a.x) * (c.y - a.y) - (i128)(b.y - a.y) * (c.x - a.x);
    };
    auto points = polygon;
    std::sort(points.begin(), points.end(), [](Point64 a, Point64 b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });
    points.erase(std::unique(points.begin(), points.end()), points.end());
    if (points.size() < 3) {
        return false;
    }
    Clipper2Lib::Path64 hull;
    for (Point64 point : points) {
        while (hull.size() >= 2 && orientation(hull[hull.size() - 2], hull.back(), point) <= 0) {
            hull.pop_back();
        }
        hull.push_back(point);
    }
    const size_t lower = hull.size();
    for (auto it = points.rbegin() + 1; it != points.rend(); ++it) {
        while (hull.size() > lower && orientation(hull[hull.size() - 2], hull.back(), *it) <= 0) {
            hull.pop_back();
        }
        hull.push_back(*it);
    }
    hull.pop_back();
    if (hull.size() < 3) {
        return false;
    }
    auto asVector = [](Point64 p) { return Vec2((double)p.x, (double)p.y); };
    auto distance = [](Vec2 point, Vec2 a, Vec2 b) {
        const Vec2 chord = b - a;
        const Vec2 v = point - a;
        const double t = chord.lengthSquared() > 0.0 ? std::clamp(v.dot(chord) / chord.lengthSquared(), 0.0, 1.0) : 0.0;
        return (v - chord * t).length();
    };
    // A segment whose endpoints are in one target edge's capsule stays entirely in it.
    // Split only at transitions between capsules; this certifies both directed boundary errors.
    std::function<bool(Vec2, Vec2, const Clipper2Lib::Path64 &, int)> covered;
    covered = [&](Vec2 a, Vec2 b, const Clipper2Lib::Path64 &boundary, int depth) {
        double nearestA = INFINITY;
        double nearestB = INFINITY;
        for (size_t i = 0; i < boundary.size(); ++i) {
            const Vec2 c = asVector(boundary[i]);
            const Vec2 d = asVector(boundary[(i + 1) % boundary.size()]);
            const double da = distance(a, c, d);
            const double db = distance(b, c, d);
            if (std::max(da, db) <= gridBudget) {
                return true;
            }
            nearestA = std::min(nearestA, da);
            nearestB = std::min(nearestB, db);
        }
        if (nearestA > gridBudget || nearestB > gridBudget || depth >= 64) {
            return false;
        }
        const Vec2 mid = a + (b - a) * 0.5;
        if (mid == a || mid == b) {
            return false;
        }
        return covered(a, mid, boundary, depth + 1) && covered(mid, b, boundary, depth + 1);
    };
    for (size_t i = 0; i < polygon.size(); ++i) {
        if (!covered(asVector(polygon[i]), asVector(polygon[(i + 1) % polygon.size()]), hull, 0)) {
            return false;
        }
    }
    for (size_t i = 0; i < hull.size(); ++i) {
        if (!covered(asVector(hull[i]), asVector(hull[(i + 1) % hull.size()]), polygon, 0)) {
            return false;
        }
    }
    polygon = std::move(hull);
    return true;
}

/// Canonicalise each sweep image on the shared grid before it reaches the set union.
bool canonicalizePieces(std::vector<std::vector<Vec2>> &pieces, const Quantizer &q, double foldBudget = 0.0) {
    std::vector<std::vector<Vec2>> canonical;
    for (const auto &piece : pieces) {
        auto polygon = q.toGrid(piece);
        if (polygon.empty()) {
            continue;
        }
        i128 area = 0;
        for (size_t i = 0; i < polygon.size(); ++i) {
            const auto &a = polygon[i];
            const auto &b = polygon[(i + 1) % polygon.size()];
            area += (i128)a.x * b.y - (i128)a.y * b.x;
        }
        if (area < 0) {
            std::reverse(polygon.begin(), polygon.end());
        }
        if (area == 0) {
            // Only a collinear grid image is a legitimate quantisation loss.
            const auto a = polygon.front();
            auto b = a;
            for (const auto &v : polygon) {
                if (v != a) {
                    b = v;
                    break;
                }
            }
            for (const auto &v : polygon) {
                if ((i128)(b.x - a.x) * (v.y - a.y) != (i128)(b.y - a.y) * (v.x - a.x)) {
                    return false;
                }
            }
            continue;
        }
        Clipper2Lib::Paths64 set{ polygon };
        if (!ipr::polygon::validatePolygons(set).valid()) {
            if (!(foldBudget > 0.0) || !boundedFoldHull(polygon, foldBudget * q.scale)) {
                return false;
            }
            set = { std::move(polygon) };
            if (!ipr::polygon::validatePolygons(set).valid()) {
                return false;
            }
        }
        for (const auto &path : set) {
            std::vector<Vec2> vertices;
            for (const auto &v : path) {
                vertices.push_back(q.fromGrid(v));
            }
            canonical.push_back(std::move(vertices));
        }
    }
    pieces = std::move(canonical);
    return true;
}

/// Angular step for a chord sagitta bound on a circle of radius `r`.
double arcStep(double r, double sagitta) {
    if (r <= 0.0) {
        return std::numbers::pi;
    }
    return 4.0 * std::asin(std::sqrt(std::min((sagitta / r) * 0.5, 1.0)));
}

size_t arcCount(double r, double sweep, double sagitta, size_t minimum) {
    const double step = arcStep(r, sagitta);
    const double required = std::ceil(std::fabs(sweep) / step);
    if (!std::isfinite(required) || required > kMaximumStrokeVertices) {
        throw StrokeFailure("round arc requires " + precisionValue(required) +
                            " vertices at sagitta " + precisionValue(sagitta) +
                            "; vertex limit is " + std::to_string(kMaximumStrokeVertices));
    }
    size_t n = std::max(minimum, static_cast<size_t>(required));
    // Stable sagitta evaluation, including the last rounding of the segment count.
    while (2.0 * r * std::pow(std::sin(std::fabs(sweep) / (4.0 * n)), 2) > sagitta) {
        requireVertexBudget(++n, kMaximumStrokeVertices, sagitta);
    }
    return n;
}

/// Appends the interior points of the arc from angle `a0` sweeping by `sweep` (signed).
void appendArc(std::vector<Vec2> &poly, Vec2 centre, double r, double a0, double sweep, double sagitta) {
    const size_t n = arcCount(r, sweep, sagitta, 1);
    for (size_t k = 1; k < n; ++k) {
        const double a = a0 + sweep * (double)k / (double)n;
        poly.push_back(centre + Vec2(std::cos(a), std::sin(a)) * r);
    }
}

std::vector<Vec2> disc(Vec2 centre, double r, double sagitta) {
    const size_t n = arcCount(r, 2.0 * std::numbers::pi, sagitta, 3);
    std::vector<Vec2> poly;
    for (size_t k = 0; k < n; ++k) {
        const double a = 2.0 * std::numbers::pi * (double)k / (double)n;
        poly.push_back(centre + Vec2(std::cos(a), std::sin(a)) * r);
    }
    return poly;
}

double angleOf(Vec2 v) {
    return std::atan2(v.y, v.x);
}

// MARK: - Sweep pieces

struct BilinearPatch {
    Vec2 p00, p01, p10, p11;  // p[s][u]: s along the step, u from B (0) to A (1)

    Vec2 map(double s, double u) const {
        return p00 * ((1.0 - s) * (1.0 - u)) + p01 * ((1.0 - s) * u) + p10 * (s * (1.0 - u)) + p11 * (s * u);
    }
};

struct ParamPoint {
    double s;
    double u;
    /// Whether the edge starting at this point lies on the fold line.
    bool foldEdge;
};

void mapFoldEdge(const BilinearPatch &patch, ParamPoint a, ParamPoint b, double sagitta, int depth,
                 std::vector<Vec2> &out) {
    const Vec2 pa = patch.map(a.s, a.u);
    const Vec2 pb = patch.map(b.s, b.u);
    const ParamPoint m = { 0.5 * (a.s + b.s), 0.5 * (a.u + b.u), true };
    const Vec2 pm = patch.map(m.s, m.u);
    const Vec2 chordMid = (pa + pb) * 0.5;
    if ((pm - chordMid).length() <= 0.5 * sagitta) {
        out.push_back(pb);
        return;
    }
    if (depth >= 14 || (m.s == a.s && m.u == a.u) || (m.s == b.s && m.u == b.u)) {
        throw StrokeFailure("fold arc error " + precisionValue((pm - chordMid).length()) +
                            " exceeds budget " + precisionValue(0.5 * sagitta) + "; depth limit is 14");
    }
    requireVertexBudget(out.size() + 1, kMaximumStrokeVertices, sagitta);
    mapFoldEdge(patch, a, m, sagitta, depth + 1, out);
    mapFoldEdge(patch, m, b, sagitta, depth + 1, out);
}

/// Emits the image of the unit square under the bilinear sweep as positively oriented simple
/// polygons. Returns false when a fold half's mapped boundary is not simple (caller subdivides).
bool emitSweep(
    const BilinearPatch &patch,
    double sagitta,
    std::vector<std::vector<Vec2>> &out,
    const std::vector<double> &startSplits = {},
    const std::vector<double> &endSplits = {}
) {
    const Vec2 E = patch.p10 - patch.p00;
    const Vec2 F = patch.p01 - patch.p00;
    const Vec2 D = patch.p11 - patch.p10 - patch.p01 + patch.p00;
    const double c0 = E.cross(F);
    const double c1 = E.cross(D);
    const double c2 = D.cross(F);
    const double corners[4] = { c0, c0 + c1, c0 + c2, c0 + c1 + c2 };
    // A product-based roundoff bound does not discard long, narrow rectangles.
    const double productScale = std::fabs(E.x * F.y) + std::fabs(E.y * F.x) +
                                std::fabs(E.x * D.y) + std::fabs(E.y * D.x) +
                                std::fabs(D.x * F.y) + std::fabs(D.y * F.x);
    const double noise = 16.0 * std::numeric_limits<double>::epsilon() * productScale;
    bool anyPositive = false, anyNegative = false;
    for (double d : corners) {
        if (d != 0.0 && std::fabs(d) <= noise) {
            return false;
        }
        anyPositive |= d > 0.0;
        anyNegative |= d < 0.0;
    }
    if (!anyPositive && !anyNegative) {
        return true;  // zero area
    }
    if (!(anyPositive && anyNegative)) {
        std::vector<Vec2> polygon{ patch.p00, patch.p10 };
        for (double u : endSplits) {
            polygon.push_back(patch.map(1.0, u));
        }
        polygon.push_back(patch.p11);
        polygon.push_back(patch.p01);
        for (auto it = startSplits.rbegin(); it != startSplits.rend(); ++it) {
            polygon.push_back(patch.map(0.0, *it));
        }
        pushPositive(out, std::move(polygon));
        return true;
    }

    // Fold: split the parameter square by the line c0 + c1·s + c2·u = 0.
    auto L = [&](double s, double u) { return c0 + c1 * s + c2 * u; };
    const double lineScale = std::fabs(c0) + std::fabs(c1) + std::fabs(c2);
    const ParamPoint square[4] = { { 0, 0, false }, { 1, 0, false }, { 1, 1, false }, { 0, 1, false } };

    for (int sign = 0; sign < 2; ++sign) {
        const double keep = sign == 0 ? 1.0 : -1.0;
        std::vector<ParamPoint> half;
        for (int i = 0; i < 4; ++i) {
            const ParamPoint a = square[i];
            const ParamPoint b = square[(i + 1) % 4];
            const double la = keep * L(a.s, a.u);
            const double lb = keep * L(b.s, b.u);
            if (la >= 0.0) {
                half.push_back({ a.s, a.u, false });
            }
            if ((la > 0.0 && lb < 0.0) || (la < 0.0 && lb > 0.0)) {
                const double t = la / (la - lb);
                half.push_back({ a.s + (b.s - a.s) * t, a.u + (b.u - a.u) * t, false });
            }
        }
        if (half.size() < 3) {
            continue;
        }
        // Mark the edge(s) lying on the fold line: both endpoints have L == 0 (within rounding) and
        // the edge is not along a square side.
        auto onFold = [&](const ParamPoint &q) { return std::fabs(L(q.s, q.u)) <= 1e-12 * lineScale; };
        for (size_t i = 0; i < half.size(); ++i) {
            const ParamPoint &a = half[i];
            const ParamPoint &b = half[(i + 1) % half.size()];
            const bool alongSide = (a.s == b.s && (a.s == 0.0 || a.s == 1.0)) || (a.u == b.u && (a.u == 0.0 || a.u == 1.0));
            half[i].foldEdge = onFold(a) && onFold(b) && !alongSide;
        }
        std::vector<Vec2> poly;
        for (size_t i = 0; i < half.size(); ++i) {
            const ParamPoint &a = half[i];
            const ParamPoint &b = half[(i + 1) % half.size()];
            if (poly.empty()) {
                poly.push_back(patch.map(a.s, a.u));
            }
            if (a.s == b.s && (a.s == 0.0 || a.s == 1.0)) {
                const auto &splits = a.s == 0.0 ? startSplits : endSplits;
                if (a.u < b.u) {
                    for (double u : splits) {
                        if (u > a.u && u < b.u) {
                            poly.push_back(patch.map(a.s, u));
                        }
                    }
                } else {
                    for (auto it = splits.rbegin(); it != splits.rend(); ++it) {
                        if (*it < a.u && *it > b.u) {
                            poly.push_back(patch.map(a.s, *it));
                        }
                    }
                }
                poly.push_back(patch.map(b.s, b.u));
            } else if (a.foldEdge) {
                mapFoldEdge(patch, a, b, sagitta, 0, poly);
            } else {
                poly.push_back(patch.map(b.s, b.u));
            }
        }
        if (!poly.empty() && poly.front() == poly.back()) {
            poly.pop_back();
        }
        if (poly.size() < 3) {
            continue;
        }
        pushPositive(out, std::move(poly));
    }
    return true;
}

// MARK: - Sampling

struct Sample {
    Vec2 a;  // c + h·n
    Vec2 b;  // c − h·n
};

struct Sampler {
    double h;
    const StrokeOptions &options;
    std::vector<std::vector<Vec2>> &out;
    double worst = 0.0;
    bool ok = true;
    std::string diagnostic;

    /// Bound on the interpolation error of both offset curves over the node, or infinity.
    double errorBound(const Cubic &c) const {
        const DirectionGenerator g = DirectionGenerator::of(c);
        const double gmin = g.minimumMagnitude();
        if (gmin <= 0.0) {
            return std::numeric_limits<double>::infinity();
        }
        const double gd1 = g.maximumDerivative();
        const double gd2 = g.maximumSecondDerivative();
        const double normalDD = 2.0 * gd2 / gmin + 3.0 * gd1 * gd1 / (gmin * gmin);
        const Vec2 d0 = c.p[0] - c.p[1] * 2.0 + c.p[2];
        const Vec2 d1 = c.p[1] - c.p[2] * 2.0 + c.p[3];
        const double curveDD = 6.0 * std::max(d0.length(), d1.length());
        return 0.125 * (curveDD + h * normalDD);
    }

    /// Subdivides until the bound holds; appends accepted steps in order.
    void collect(const Cubic &c, int depth, std::vector<std::pair<Cubic, int>> &steps) {
        if (!ok) {
            return;
        }
        const double e = errorBound(c);
        if (e <= options.sagitta) {
            worst = std::max(worst, e);
            requireVertexBudget((steps.size() + 1) * 4, options.maxVertices, options.sagitta);
            steps.push_back({ c, depth });
            return;
        }
        if (depth >= options.maxDepth) {
            ok = false;
            diagnostic = "stroke sampling error " + precisionValue(e) + " exceeds sagitta budget " +
                         precisionValue(options.sagitta) + "; depth limit is " + std::to_string(options.maxDepth);
            return;
        }
        Cubic left, right;
        c.split(0.5, left, right);
        collect(left, depth + 1, steps);
        collect(right, depth + 1, steps);
    }

    Sample sampleAt(const Cubic &c, double t) const {
        const Vec2 n = unitTangent(c, t).perp();
        const Vec2 p = t == 0.0 ? c.p[0] : c.p[3];
        return { p + n * h, p - n * h };
    }

    void run(const Cubic &part) {
        std::vector<std::pair<Cubic, int>> steps;
        collect(part, 0, steps);
        if (!ok) {
            return;
        }
        // Resolve both neighbours' fold vertices before emitting either shared boundary.
        // The parameter order is shared; no proximity-based vertex insertion is needed.
        while (true) {
            std::vector<Sample> samples{ sampleAt(steps.front().first, 0.0) };
            for (const auto &step : steps) {
                samples.push_back(sampleAt(step.first, 1.0));
            }
            std::vector<BilinearPatch> patches;
            std::vector<std::vector<double>> splits(samples.size());
            for (size_t i = 0; i < steps.size(); ++i) {
                BilinearPatch patch{ samples[i].b, samples[i].a, samples[i + 1].b, samples[i + 1].a };
                patches.push_back(patch);
                const Vec2 E = patch.p10 - patch.p00;
                const Vec2 F = patch.p01 - patch.p00;
                const Vec2 D = patch.p11 - patch.p10 - patch.p01 + patch.p00;
                const double c0 = E.cross(F);
                const double c1 = E.cross(D);
                const double c2 = D.cross(F);
                if (c2 != 0.0) {
                    for (int end = 0; end < 2; ++end) {
                        const double u = -(c0 + end * c1) / c2;
                        if (u > 0.0 && u < 1.0) {
                            splits[i + end].push_back(u);
                        }
                    }
                }
            }
            for (auto &boundary : splits) {
                std::sort(boundary.begin(), boundary.end());
                boundary.erase(std::unique(boundary.begin(), boundary.end()), boundary.end());
            }
            std::vector<std::vector<Vec2>> prepared;
            size_t generated = vertexCount(out);
            bool retry = false;
            for (size_t i = 0; i < patches.size(); ++i) {
                std::vector<std::vector<Vec2>> pieces;
                if (!emitSweep(patches[i], options.sagitta, pieces, splits[i], splits[i + 1]) ||
                    !canonicalizePieces(pieces, *options.quantizer, options.sagitta * 0.25)) {
                    if (steps[i].second >= options.maxDepth) {
                        ok = false;
                        diagnostic = "stroke grid image cannot be made simple at sagitta " +
                                     precisionValue(options.sagitta) + "; depth limit is " + std::to_string(options.maxDepth);
                        return;
                    }
                    Cubic left, right;
                    steps[i].first.split(0.5, left, right);
                    const int depth = steps[i].second + 1;
                    steps[i] = { left, depth };
                    steps.insert(steps.begin() + static_cast<long>(i) + 1, { right, depth });
                    requireVertexBudget(steps.size() * 4, options.maxVertices, options.sagitta);
                    retry = true;
                    break;
                }
                for (auto &piece : pieces) {
                    generated += piece.size();
                    requireVertexBudget(generated, options.maxVertices, options.sagitta);
                    prepared.push_back(std::move(piece));
                }
            }
            if (retry) {
                continue;
            }
            for (auto &piece : prepared) {
                out.push_back(std::move(piece));
            }
            return;
        }
    }
};

// MARK: - Joins and caps

void emitJoin(Vec2 v, Vec2 tIn, Vec2 tOut, double h, const StrokeStyle &style, double sagitta,
              std::vector<std::vector<Vec2>> &out) {
    const double turn = tIn.cross(tOut);
    const double along = tIn.dot(tOut);
    if (std::fabs(turn) < kSmoothCross && along > 0.0) {
        return;  // smooth
    }
    if (std::fabs(turn) < kSmoothCross && along < 0.0) {
        // Reversal: the pen turns 180°. Only a round join has area.
        if (style.join == LineJoin::Round) {
            pushPositive(out, disc(v, h, sagitta));
        }
        return;
    }
    // Outer side is opposite to the turn direction.
    const double side = turn > 0.0 ? -1.0 : 1.0;
    const Vec2 mIn = tIn.perp() * side;
    const Vec2 mOut = tOut.perp() * side;
    const Vec2 pIn = v + mIn * h;
    const Vec2 pOut = v + mOut * h;
    switch (style.join) {
        case LineJoin::Bevel:
            pushPositive(out, { v, pIn, pOut });
            break;
        case LineJoin::Miter: {
            const double psi = std::acos(std::clamp(along, -1.0, 1.0));
            const double ratio = 1.0 / std::cos(0.5 * psi);
            if (ratio <= style.miterLimit) {
                const Vec2 m = v + (mIn + mOut) * (h / (1.0 + mIn.dot(mOut)));
                pushPositive(out, { v, pIn, m, pOut });
            } else {
                pushPositive(out, { v, pIn, pOut });
            }
            break;
        }
        case LineJoin::Round: {
            std::vector<Vec2> poly = { v, pIn };
            const double a0 = angleOf(mIn);
            double sweep = angleOf(mOut) - a0;
            while (sweep > std::numbers::pi) { sweep -= 2.0 * std::numbers::pi; }
            while (sweep < -std::numbers::pi) { sweep += 2.0 * std::numbers::pi; }
            appendArc(poly, v, h, a0, sweep, sagitta);
            poly.push_back(pOut);
            pushPositive(out, std::move(poly));
            break;
        }
    }
}

/// Cap at `v` where the path's tangent `t` points *out of* the stroke body (for a start cap pass
/// the negated start tangent).
void emitCap(Vec2 v, Vec2 t, double h, const StrokeStyle &style, double sagitta, std::vector<std::vector<Vec2>> &out) {
    const Vec2 n = t.perp();
    switch (style.cap) {
        case LineCap::Butt:
            break;
        case LineCap::Square:
            pushPositive(out, { v - n * h, v - n * h + t * h, v + n * h + t * h, v + n * h });
            break;
        case LineCap::Round: {
            // From −n through t to +n.
            std::vector<Vec2> poly = { v - n * h };
            appendArc(poly, v, h, angleOf(-n), std::numbers::pi, sagitta);
            poly.push_back(v + n * h);
            pushPositive(out, std::move(poly));
            break;
        }
    }
}

struct Part {
    Cubic cubic;
    bool cuspBefore = false;  // this part starts at an exact cusp
};

std::vector<Part> partsOf(const Subpath &subpath) {
    std::vector<Part> parts;
    for (const Cubic &segment : subpath.segments) {
        const std::vector<double> cusps = DirectionGenerator::of(segment).zeros();
        if (cusps.empty()) {
            parts.push_back({ segment, false });
            continue;
        }
        Cubic rest = segment;
        double t0 = 0.0;
        bool cuspBefore = false;
        for (double tc : cusps) {
            const double local = (tc - t0) / (1.0 - t0);
            Cubic left, right;
            rest.split(local, left, right);
            // Snap the coincident control points so the direction generator reduces exactly.
            left.p[2] = left.p[3];
            right.p[1] = right.p[0];
            if (!left.isDegenerate(0.0)) {
                parts.push_back({ left, cuspBefore });
            }
            rest = right;
            t0 = tc;
            cuspBefore = true;
        }
        if (!rest.isDegenerate(0.0)) {
            parts.push_back({ rest, cuspBefore });
        }
    }
    return parts;
}

}  // namespace

bool sweepImagePolygons(Vec2 b0, Vec2 a0, Vec2 b1, Vec2 a1, double sagitta, std::vector<std::vector<Vec2>> &out) {
    BilinearPatch patch;
    patch.p00 = b0;
    patch.p01 = a0;
    patch.p10 = b1;
    patch.p11 = a1;
    try {
        return emitSweep(patch, sagitta, out);
    } catch (const StrokeFailure &) {
        return false;
    }
}

static StrokePieces strokeSubpathImpl(const Subpath &subpath, const StrokeStyle &style, const StrokeOptions &options) {
    StrokePieces result;
    const double h = 0.5 * style.width;
    if (!(h > 0.0)) {
        return result;
    }
    const double sagitta = options.sagitta;

    if (subpath.segments.empty()) {
        if (subpath.hadZeroLengthSegment) {
            if (style.cap == LineCap::Round) {
                pushPositive(result.polygons, disc(subpath.start, h, sagitta));
            } else if (style.cap == LineCap::Square) {
                const Vec2 v = subpath.start;
                pushPositive(result.polygons, { v + Vec2(-h, -h), v + Vec2(h, -h), v + Vec2(h, h), v + Vec2(-h, h) });
            }
            result.errorBound = sagitta;
        }
        return result;
    }

    std::vector<Part> parts = partsOf(subpath);
    if (parts.empty()) {
        return result;
    }

    Sampler sampler{ h, options, result.polygons };
    for (size_t i = 0; i < parts.size(); ++i) {
        const Part &part = parts[i];
        if (i > 0) {
            emitJoin(part.cubic.p[0], unitTangent(parts[i - 1].cubic, 1.0), unitTangent(part.cubic, 0.0), h, style, sagitta, result.polygons);
        }
        sampler.run(part.cubic);
        if (!sampler.ok) {
            result.ok = false;
            result.diagnostic = sampler.diagnostic;
            return result;
        }
    }

    if (subpath.closed) {
        emitJoin(parts.front().cubic.p[0], unitTangent(parts.back().cubic, 1.0), unitTangent(parts.front().cubic, 0.0), h, style, sagitta, result.polygons);
    } else {
        emitCap(parts.front().cubic.p[0], -unitTangent(parts.front().cubic, 0.0), h, style, sagitta, result.polygons);
        emitCap(parts.back().cubic.p[3], unitTangent(parts.back().cubic, 1.0), h, style, sagitta, result.polygons);
    }
    // The total pre-grid boundary budget is at most 2*sagitta: interpolation <= sagitta,
    // fold polygonisation <= sagitta/2 and bounded fold merging <= sagitta/4.
    result.errorBound = std::max(sampler.worst, sagitta);
    return result;
}

StrokePieces strokeSubpath(const Subpath &subpath, const StrokeStyle &style, const StrokeOptions &options) {
    try {
        if (!(options.sagitta > 0.0) || !std::isfinite(options.sagitta)) {
            throw StrokeFailure("stroke sagitta must be positive and finite");
        }
        StrokeOptions prepared = options;
        if (!prepared.quantizer) {
            double extent = std::max(std::fabs(subpath.start.x), std::fabs(subpath.start.y));
            for (const Cubic &c : subpath.segments) {
                for (Vec2 p : c.p) {
                    extent = std::max({ extent, std::fabs(p.x), std::fabs(p.y) });
                }
            }
            Quantizer q;
            if (!Quantizer::forTolerance(options.sagitta, extent + style.width * std::max(1.0, style.miterLimit), q)) {
                throw StrokeFailure("stroke coordinates leave the quantizer envelope");
            }
            prepared.quantizer = q;
        }
        StrokePieces result = strokeSubpathImpl(subpath, style, prepared);
        if (result.ok && !canonicalizePieces(result.polygons, *prepared.quantizer)) {
            throw StrokeFailure("stroke shared boundaries are not simple on the preparation grid");
        }
        requireVertexBudget(vertexCount(result.polygons), options.maxVertices, options.sagitta);
        return result;
    } catch (const StrokeFailure &failure) {
        StrokePieces result;
        result.ok = false;
        result.diagnostic = failure.what();
        return result;
    }
}

StrokePieces strokePath(const Data &data, const StrokeStyle &style, const StrokeOptions &options) {
    StrokePieces result;
    size_t total = 0;
    for (const Subpath &subpath : subpathsOf(data)) {
        StrokeOptions remaining = options;
        remaining.maxVertices = options.maxVertices - total;
        StrokePieces piece = strokeSubpath(subpath, style, remaining);
        if (!piece.ok) {
            result.ok = false;
            result.diagnostic = piece.diagnostic;
            return result;
        }
        total += vertexCount(piece.polygons);
        for (auto &polygon : piece.polygons) {
            result.polygons.push_back(std::move(polygon));
        }
        result.errorBound = std::max(result.errorBound, piece.errorBound);
    }
    return result;
}

}  // namespace ipr::path
