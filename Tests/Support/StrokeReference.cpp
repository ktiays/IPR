//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Support/StrokeReference.h"
#include <algorithm>
#include <cmath>
#include <functional>

using namespace ipr::path;

namespace iprtest {

namespace {

std::vector<double> powerToBernstein(const std::vector<double> &a);

int signChanges(const std::vector<double> &b) {
    int changes = 0;
    int last = 0;
    for (double v : b) {
        const int s = (v > 0) - (v < 0);
        if (s == 0) {
            continue;
        }
        if (last != 0 && s != last) {
            ++changes;
        }
        last = s;
    }
    return changes;
}

void deCasteljau(const std::vector<double> &b, std::vector<double> &left, std::vector<double> &right) {
    const size_t n = b.size();
    std::vector<double> row = b;
    left.assign(n, 0.0);
    right.assign(n, 0.0);
    left[0] = row[0];
    right[n - 1] = row[n - 1];
    for (size_t level = 1; level < n; ++level) {
        for (size_t i = 0; i + level < n; ++i) {
            row[i] = 0.5 * (row[i] + row[i + 1]);
        }
        left[level] = row[0];
        right[n - 1 - level] = row[n - 1 - level];
    }
}

double evalBernstein(const std::vector<double> &b, double t) {
    std::vector<double> row = b;
    for (size_t level = 1; level < b.size(); ++level) {
        for (size_t i = 0; i + level < b.size(); ++i) {
            row[i] = (1.0 - t) * row[i] + t * row[i + 1];
        }
    }
    return row[0];
}

void isolate(const std::vector<double> &b, double t0, double t1, double minWidth, std::vector<double> &out) {
    const int changes = signChanges(b);
    if (changes == 0) {
        // A root can still sit exactly at an endpoint with a zero coefficient.
        if (b.front() == 0.0) { out.push_back(t0); }
        if (b.back() == 0.0) { out.push_back(t1); }
        return;
    }
    if (t1 - t0 <= minWidth) {
        out.push_back(0.5 * (t0 + t1));
        return;
    }
    if (changes == 1) {
        // Bisect on the polynomial value.
        double lo = t0, hi = t1;
        double flo = evalBernstein(b, 0.0), fhi = evalBernstein(b, 1.0);
        if (flo == 0.0) { out.push_back(t0); return; }
        if (fhi == 0.0) { out.push_back(t1); return; }
        // Map [t0, t1] to local [0, 1].
        double a = 0.0, c = 1.0;
        for (int i = 0; i < 200 && (hi - lo) > minWidth; ++i) {
            const double m = 0.5 * (a + c);
            const double fm = evalBernstein(b, m);
            if (fm == 0.0) { a = c = m; break; }
            if ((fm < 0) == (flo < 0)) { a = m; flo = fm; } else { c = m; }
            lo = t0 + (t1 - t0) * a;
            hi = t0 + (t1 - t0) * c;
        }
        out.push_back(t0 + (t1 - t0) * 0.5 * (a + c));
        return;
    }
    std::vector<double> left, right;
    deCasteljau(b, left, right);
    const double tm = 0.5 * (t0 + t1);
    isolate(left, t0, tm, minWidth, out);
    isolate(right, tm, t1, minWidth, out);
}

/// The geometric tangent direction as a polynomial in the power basis: the hodograph c'(t) with
/// vanishing factors of t (coincident p0, p1) or (1 − t) (coincident p2, p3) divided out, so an end
/// with a coincident control point has a well-defined direction and is not a cusp. Derived here
/// independently of the production direction generator.
std::vector<Vec2> directionPolynomialPower(const Cubic &c) {
    const Vec2 a = c.p[1] - c.p[0];
    const Vec2 b = c.p[2] - c.p[1];
    const Vec2 d = c.p[3] - c.p[2];
    // c'(t)/3 = (1−t)²a + 2t(1−t)b + t²d = a + 2(b − a)t + (a − 2b + d)t²
    std::vector<Vec2> q = { a, (b - a) * 2.0, a - b * 2.0 + d };
    auto isZero = [](Vec2 v) { return v.x == 0.0 && v.y == 0.0; };
    // Divide out t while the constant term vanishes.
    while (q.size() > 1 && isZero(q[0])) {
        q.erase(q.begin());
    }
    // Divide out (1 − t) while q(1) vanishes: synthetic division by (t − 1) then negate.
    auto sumAt1 = [&]() { Vec2 s; for (const Vec2 &v : q) { s = s + v; } return s; };
    while (q.size() > 1 && isZero(sumAt1())) {
        // q(t) = (1 − t)·r(t); r has degree n−1: r_k = −Σ_{j≤k} q_j ... use synthetic division by (t−1).
        std::vector<Vec2> r(q.size() - 1);
        Vec2 carry;
        for (size_t k = q.size() - 1; k > 0; --k) {
            carry = q[k] + carry;
            r[k - 1] = carry;
        }
        // q(t) = (t − 1)·r(t) ⇒ (1 − t)·(−r(t)).
        for (Vec2 &v : r) { v = -v; }
        q = r;
    }
    return q;
}

/// Power-basis coefficients of the polynomial (p − c(t))·G(t), G the direction polynomial.
std::vector<double> footPolynomialPower(const Cubic &c, Vec2 p) {
    const Vec2 a0 = c.p[0];
    const Vec2 a1 = (c.p[1] - c.p[0]) * 3.0;
    const Vec2 a2 = (c.p[0] - c.p[1] * 2.0 + c.p[2]) * 3.0;
    const Vec2 a3 = c.p[3] - c.p[2] * 3.0 + c.p[1] * 3.0 - c.p[0];
    const Vec2 A[4] = { a0, a1, a2, a3 };
    const std::vector<Vec2> G = directionPolynomialPower(c);
    std::vector<double> poly(4 + G.size() - 1, 0.0);
    for (int k = 0; k < 4; ++k) {
        const Vec2 term = (k == 0 ? p - A[0] : -A[k]);
        for (size_t j = 0; j < G.size(); ++j) {
            poly[k + j] += term.dot(G[j]);
        }
    }
    return poly;
}

/// Parameters in (0, 1) where the direction polynomial vanishes: genuine cusps.
std::vector<double> cuspParametersReference(const Cubic &c) {
    const std::vector<Vec2> G = directionPolynomialPower(c);
    std::vector<double> gx, gy;
    for (const Vec2 &v : G) { gx.push_back(v.x); gy.push_back(v.y); }
    double scale = 0.0;
    for (const Vec2 &v : G) { scale = std::max({ scale, std::fabs(v.x), std::fabs(v.y) }); }
    std::vector<double> result;
    if (scale == 0.0) { return result; }
    auto evalPower = [](const std::vector<double> &q, double t) { double r = 0, tp = 1; for (double v : q) { r += v * tp; tp *= t; } return r; };
    for (double t : bernsteinRoots(powerToBernstein(gx))) {
        if (t > 0 && t < 1 && std::fabs(evalPower(gy, t)) <= 1e-9 * scale) { result.push_back(t); }
    }
    for (double t : bernsteinRoots(powerToBernstein(gy))) {
        if (t > 0 && t < 1 && std::fabs(evalPower(gx, t)) <= 1e-9 * scale) { result.push_back(t); }
    }
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end(), [](double a, double b) { return std::fabs(a - b) < 1e-9; }), result.end());
    return result;
}

/// Power → Bernstein basis of degree n: b_i = Σ_{k≤i} C(i,k)/C(n,k) · a_k.
std::vector<double> powerToBernstein(const std::vector<double> &a) {
    const size_t n = a.size() - 1;
    auto choose = [](size_t nn, size_t kk) {
        double r = 1.0;
        for (size_t i = 1; i <= kk; ++i) {
            r = r * (double)(nn - kk + i) / (double)i;
        }
        return r;
    };
    std::vector<double> b(n + 1, 0.0);
    for (size_t i = 0; i <= n; ++i) {
        for (size_t k = 0; k <= i; ++k) {
            b[i] += choose(i, k) / choose(n, k) * a[k];
        }
    }
    return b;
}

Vec2 tangentAt(const Cubic &c, double t) {
    Vec2 value;
    double power = 1.0;
    for (Vec2 coefficient : directionPolynomialPower(c)) {
        value = value + coefficient * power;
        power *= t;
    }
    return value.normalized();
}

bool inTriangle(Vec2 p, Vec2 a, Vec2 b, Vec2 c) {
    const double s1 = (b - a).cross(p - a);
    const double s2 = (c - b).cross(p - b);
    const double s3 = (a - c).cross(p - c);
    return (s1 >= 0 && s2 >= 0 && s3 >= 0) || (s1 <= 0 && s2 <= 0 && s3 <= 0);
}

/// Bernstein derivative: n·(b_{i+1} − b_i).
std::vector<double> bernsteinDerivative(const std::vector<double> &b) {
    const double n = (double)(b.size() - 1);
    std::vector<double> d;
    for (size_t i = 0; i + 1 < b.size(); ++i) {
        d.push_back(n * (b[i + 1] - b[i]));
    }
    return d;
}

}  // namespace

std::vector<double> bernsteinRoots(std::vector<double> coefficients, double minWidth) {
    std::vector<double> out;
    isolate(coefficients, 0.0, 1.0, minWidth, out);
    // Repeated roots touch zero without a sign change and Descartes' bound does not force their
    // detection, so stationary points of the polynomial (roots of the derivative, recursively) with
    // a vanishing value are added explicitly.
    double scale = 0.0;
    for (double v : coefficients) { scale = std::max(scale, std::fabs(v)); }
    if (coefficients.size() > 2 && scale > 0.0) {
        for (double t : bernsteinRoots(bernsteinDerivative(coefficients), minWidth)) {
            if (std::fabs(evalBernstein(coefficients, t)) <= 1e-9 * scale) {
                out.push_back(t);
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end(), [](double a, double b) { return std::fabs(a - b) < 1e-9; }), out.end());
    return out;
}

std::vector<double> footParameters(const Cubic &c, Vec2 p) {
    return bernsteinRoots(powerToBernstein(footPolynomialPower(c, p)));
}

double distanceToCubic(const Cubic &c, Vec2 p) {
    double best = std::min((p - c.p[0]).length(), (p - c.p[3]).length());
    for (double t : footParameters(c, p)) {
        best = std::min(best, (p - c.at(t)).length());
    }
    return best;
}

bool referenceStrokeContains(const Data &data, const StrokeStyle &style, Vec2 p) {
    const double h = 0.5 * style.width;
    for (Subpath subpath : subpathsOf(data)) {
        // Resolve stationary parameters independently, before applying body and join membership.
        std::vector<Cubic> regular;
        for (const Cubic &segment : subpath.segments) {
            Cubic rest = segment;
            double previous = 0.0;
            for (double cusp : cuspParametersReference(segment)) {
                Cubic left, right;
                rest.split((cusp - previous) / (1.0 - previous), left, right);
                left.p[2] = left.p[3];
                right.p[1] = right.p[0];
                regular.push_back(left);
                rest = right;
                previous = cusp;
            }
            regular.push_back(rest);
        }
        subpath.segments = std::move(regular);
        if (subpath.segments.empty()) {
            if (subpath.hadZeroLengthSegment) {
                if (style.cap == LineCap::Round && (p - subpath.start).length() <= h) { return true; }
                if (style.cap == LineCap::Square && std::fabs(p.x - subpath.start.x) <= h && std::fabs(p.y - subpath.start.y) <= h) { return true; }
            }
            continue;
        }
        // Body: a foot point within h on a regular piece. Stationary points are not discs.
        for (const Cubic &seg : subpath.segments) {
            for (double t : footParameters(seg, p)) {
                if ((p - seg.at(t)).length() <= h) {
                    return true;
                }
            }
        }
        // Joins between consecutive segments (and the closing join).
        const size_t n = subpath.segments.size();
        const size_t joins = subpath.closed ? n : (n > 0 ? n - 1 : 0);
        for (size_t i = 0; i < joins; ++i) {
            const Cubic &in = subpath.segments[i];
            const Cubic &outSeg = subpath.segments[(i + 1) % n];
            const Vec2 v = in.p[3];
            const Vec2 tIn = tangentAt(in, 1.0);
            const Vec2 tOut = tangentAt(outSeg, 0.0);
            const double turn = tIn.cross(tOut);
            const double along = tIn.dot(tOut);
            if (std::fabs(turn) < 1e-9 && along > 0) {
                continue;
            }
            if (style.join == LineJoin::Round) {
                if ((p - v).length() <= h) { return true; }
                continue;
            }
            if (std::fabs(turn) < 1e-9) {
                continue;  // reversal: no bevel/miter area
            }
            const double side = turn > 0 ? -1.0 : 1.0;
            const Vec2 mIn = tIn.perp() * side;
            const Vec2 mOut = tOut.perp() * side;
            const Vec2 pIn = v + mIn * h;
            const Vec2 pOut = v + mOut * h;
            if (inTriangle(p, v, pIn, pOut)) { return true; }
            if (style.join == LineJoin::Miter) {
                const double psi = std::acos(std::clamp(along, -1.0, 1.0));
                if (1.0 / std::cos(0.5 * psi) <= style.miterLimit) {
                    const Vec2 m = v + (mIn + mOut) * (h / (1.0 + mIn.dot(mOut)));
                    if (inTriangle(p, pIn, m, pOut)) { return true; }
                }
            }
        }
        // Caps.
        if (!subpath.closed) {
            const Cubic &first = subpath.segments.front();
            const Cubic &last = subpath.segments.back();
            const Vec2 ends[2] = { first.p[0], last.p[3] };
            const Vec2 outward[2] = { -tangentAt(first, 0.0), tangentAt(last, 1.0) };
            for (int e = 0; e < 2; ++e) {
                const Vec2 v = ends[e];
                const Vec2 t = outward[e];
                const Vec2 nn = t.perp();
                if (style.cap == LineCap::Round && (p - v).length() <= h) { return true; }
                if (style.cap == LineCap::Square) {
                    const double along2 = (p - v).dot(t);
                    const double across = (p - v).dot(nn);
                    if (along2 >= 0 && along2 <= h && std::fabs(across) <= h) { return true; }
                }
            }
        }
    }
    return false;
}

}  // namespace iprtest
