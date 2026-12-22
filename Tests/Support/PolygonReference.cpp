//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <numbers>
#include "Support/PolygonReference.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace iprtest {

namespace {

struct DEdge {
    double ax, ay, bx, by;
};

std::vector<DEdge> edgesOf(const Paths64 &paths) {
    std::vector<DEdge> edges;
    for (const Path64 &path : paths) {
        const size_t n = path.size();
        if (n < 2) {
            continue;
        }
        for (size_t i = 0; i < n; ++i) {
            const Point64 &a = path[i];
            const Point64 &b = path[(i + 1) % n];
            if (a.x == b.x && a.y == b.y) {
                continue;
            }
            edges.push_back({ (double)a.x, (double)a.y, (double)b.x, (double)b.y });
        }
    }
    return edges;
}

double cross(double ax, double ay, double bx, double by) {
    return ax * by - ay * bx;
}

double orientD(const DEdge &e, double px, double py) {
    return cross(e.bx - e.ax, e.by - e.ay, px - e.ax, py - e.ay);
}

bool onSegmentInterior(const DEdge &e, double px, double py) {
    const bool atEndpoint = (px == e.ax && py == e.ay) || (px == e.bx && py == e.by);
    if (atEndpoint) {
        return false;
    }
    return px >= std::min(e.ax, e.bx) && px <= std::max(e.ax, e.bx) &&
           py >= std::min(e.ay, e.by) && py <= std::max(e.ay, e.by);
}

}  // namespace

int windingAt(const Paths64 &paths, double x, double y) {
    int w = 0;
    for (const DEdge &e : edgesOf(paths)) {
        const bool belowA = e.ay <= y;
        const bool belowB = e.by <= y;
        if (belowA == belowB) {
            continue;
        }
        const double t = (y - e.ay) / (e.by - e.ay);
        const double cx = e.ax + t * (e.bx - e.ax);
        if (cx > x) {
            w += (e.by > e.ay) ? 1 : -1;
        }
    }
    return w;
}

BruteValidity bruteForceValidity(const Paths64 &paths, double deltaFraction) {
    BruteValidity result;
    const std::vector<DEdge> edges = edgesOf(paths);
    double minX = std::numeric_limits<double>::infinity(), minY = minX;
    double maxX = -minX, maxY = -minX;
    for (const DEdge &e : edges) {
        minX = std::min({ minX, e.ax, e.bx });
        maxX = std::max({ maxX, e.ax, e.bx });
        minY = std::min({ minY, e.ay, e.by });
        maxY = std::max({ maxY, e.ay, e.by });
    }
    const double extent = std::max(maxX - minX, maxY - minY);
    const double delta = std::max(extent * deltaFraction, 1e-9);

    // Pair tests.
    for (size_t i = 0; i < edges.size(); ++i) {
        for (size_t j = i + 1; j < edges.size(); ++j) {
            const DEdge &a = edges[i];
            const DEdge &b = edges[j];
            const double o1 = orientD(a, b.ax, b.ay);
            const double o2 = orientD(a, b.bx, b.by);
            const double o3 = orientD(b, a.ax, a.ay);
            const double o4 = orientD(b, a.bx, a.by);
            if (((o1 > 0 && o2 < 0) || (o1 < 0 && o2 > 0)) && ((o3 > 0 && o4 < 0) || (o3 < 0 && o4 > 0))) {
                result.valid = false;
                result.reason = "proper crossing";
                return result;
            }
            if (o1 == 0 && o2 == 0) {
                const bool useX = std::fabs(a.bx - a.ax) >= std::fabs(a.by - a.ay);
                const double aLo = useX ? std::min(a.ax, a.bx) : std::min(a.ay, a.by);
                const double aHi = useX ? std::max(a.ax, a.bx) : std::max(a.ay, a.by);
                const double bLo = useX ? std::min(b.ax, b.bx) : std::min(b.ay, b.by);
                const double bHi = useX ? std::max(b.ax, b.bx) : std::max(b.ay, b.by);
                if (std::max(aLo, bLo) < std::min(aHi, bHi)) {
                    result.valid = false;
                    result.reason = "collinear overlap";
                    return result;
                }
            }
        }
    }

    // Windings beside every edge. A T-junction vertex splits the edge's sides, so the reference
    // samples beside every sub-piece delimited by vertices lying on the edge.
    result.minWinding = std::numeric_limits<int>::max();
    result.maxWinding = std::numeric_limits<int>::min();
    for (const DEdge &e : edges) {
        std::vector<double> ts = { 0.0, 1.0 };
        for (const DEdge &o : edges) {
            for (const auto &[px, py] : { std::pair{ o.ax, o.ay }, std::pair{ o.bx, o.by } }) {
                if (orientD(e, px, py) == 0 && onSegmentInterior(e, px, py)) {
                    const double len2 = (e.bx - e.ax) * (e.bx - e.ax) + (e.by - e.ay) * (e.by - e.ay);
                    ts.push_back(((px - e.ax) * (e.bx - e.ax) + (py - e.ay) * (e.by - e.ay)) / len2);
                }
            }
        }
        std::sort(ts.begin(), ts.end());
        const double len = std::hypot(e.bx - e.ax, e.by - e.ay);
        const double nx = -(e.by - e.ay) / len;
        const double ny = (e.bx - e.ax) / len;
        for (size_t k = 0; k + 1 < ts.size(); ++k) {
            if (ts[k + 1] - ts[k] < 1e-12) {
                continue;
            }
            const double t = 0.5 * (ts[k] + ts[k + 1]);
            const double mx = e.ax + t * (e.bx - e.ax);
            const double my = e.ay + t * (e.by - e.ay);
            for (double s : { 1.0, -1.0 }) {
                const int w = windingAt(paths, mx + s * delta * nx, my + s * delta * ny);
                result.minWinding = std::min(result.minWinding, w);
                result.maxWinding = std::max(result.maxWinding, w);
            }
        }
    }
    if (edges.empty()) {
        result.minWinding = result.maxWinding = 0;
    }
    if (result.minWinding < 0 || result.maxWinding > 1) {
        result.valid = false;
        result.reason = "winding out of range";
    }
    return result;
}

Path64 rectangle(int64_t x0, int64_t y0, int64_t x1, int64_t y1, bool reversed) {
    Path64 p = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } };
    if (reversed) {
        std::reverse(p.begin(), p.end());
    }
    return p;
}

Path64 randomStar(std::mt19937_64 &rng, double cx, double cy, double rMin, double rMax, int vertexCount) {
    std::uniform_real_distribution<double> angle(0.0, 2.0 * std::numbers::pi);
    std::uniform_real_distribution<double> radius(rMin, rMax);
    std::vector<double> angles(vertexCount);
    for (double &a : angles) {
        a = angle(rng);
    }
    std::sort(angles.begin(), angles.end());
    Path64 path;
    for (double a : angles) {
        const double r = radius(rng);
        path.push_back({ (int64_t)std::llround(cx + r * std::cos(a)), (int64_t)std::llround(cy + r * std::sin(a)) });
    }
    return path;
}

Path64 randomWalk(std::mt19937_64 &rng, double cx, double cy, double radius, int vertexCount) {
    std::uniform_real_distribution<double> d(-radius, radius);
    Path64 path;
    for (int i = 0; i < vertexCount; ++i) {
        path.push_back({ (int64_t)std::llround(cx + d(rng)), (int64_t)std::llround(cy + d(rng)) });
    }
    return path;
}

std::vector<std::pair<double, double>> exactEdgeIntersections(const Paths64 &inputs) {
    std::vector<std::pair<double, double>> points;
    const std::vector<DEdge> edges = edgesOf(inputs);
    for (size_t i = 0; i < edges.size(); ++i) {
        for (size_t j = i + 1; j < edges.size(); ++j) {
            const DEdge &a = edges[i];
            const DEdge &b = edges[j];
            const double rx = a.bx - a.ax, ry = a.by - a.ay;
            const double sx = b.bx - b.ax, sy = b.by - b.ay;
            const double denom = cross(rx, ry, sx, sy);
            if (denom == 0) {
                continue;
            }
            const double t = cross(b.ax - a.ax, b.ay - a.ay, sx, sy) / denom;
            const double u = cross(b.ax - a.ax, b.ay - a.ay, rx, ry) / denom;
            if (t < 0 || t > 1 || u < 0 || u > 1) {
                continue;
            }
            points.emplace_back(a.ax + t * rx, a.ay + t * ry);
        }
    }
    return points;
}

double maxRoundingDisplacement(const Paths64 &inputs, const Paths64 &outputs, size_t &count) {
    std::set<std::pair<int64_t, int64_t>> inputVertices;
    for (const Path64 &path : inputs) {
        for (const Point64 &p : path) {
            inputVertices.insert({ p.x, p.y });
        }
    }
    const auto intersections = exactEdgeIntersections(inputs);
    double worst = 0.0;
    count = 0;
    for (const Path64 &path : outputs) {
        for (const Point64 &p : path) {
            if (inputVertices.count({ p.x, p.y })) {
                continue;
            }
            ++count;
            double best = std::numeric_limits<double>::infinity();
            for (const auto &[x, y] : intersections) {
                best = std::min(best, std::hypot(x - (double)p.x, y - (double)p.y));
            }
            for (const auto &[x, y] : inputVertices) {
                best = std::min(best, std::hypot((double)x - (double)p.x, (double)y - (double)p.y));
            }
            worst = std::max(worst, best);
        }
    }
    return worst;
}

}  // namespace iprtest

namespace iprtest {

static double pointSegmentDistance(double px, double py, double ax, double ay, double bx, double by) {
    const double dx = bx - ax, dy = by - ay;
    const double len2 = dx * dx + dy * dy;
    double t = len2 > 0 ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.0;
    t = std::max(0.0, std::min(1.0, t));
    return std::hypot(px - (ax + t * dx), py - (ay + t * dy));
}

double maxDistanceToInputEdges(const Paths64 &inputs, const Paths64 &outputs) {
    const std::vector<DEdge> edges = edgesOf(inputs);
    double worst = 0.0;
    for (const Path64 &path : outputs) {
        for (const Point64 &p : path) {
            double best = std::numeric_limits<double>::infinity();
            for (const DEdge &e : edges) {
                best = std::min(best, pointSegmentDistance((double)p.x, (double)p.y, e.ax, e.ay, e.bx, e.by));
            }
            worst = std::max(worst, best);
        }
    }
    return worst;
}

double crossingDepth(const Paths64 &paths, size_t pathA, size_t vertexA, size_t pathB, size_t vertexB) {
    auto edge = [&](size_t pi, size_t vi) {
        const Path64 &p = paths[pi];
        const Point64 &a = p[vi % p.size()];
        const Point64 &b = p[(vi + 1) % p.size()];
        return DEdge{ (double)a.x, (double)a.y, (double)b.x, (double)b.y };
    };
    const DEdge a = edge(pathA, vertexA);
    const DEdge b = edge(pathB, vertexB);
    const double rx = a.bx - a.ax, ry = a.by - a.ay;
    const double sx = b.bx - b.ax, sy = b.by - b.ay;
    const double denom = cross(rx, ry, sx, sy);
    if (denom == 0) {
        return 0.0;
    }
    const double t = cross(b.ax - a.ax, b.ay - a.ay, sx, sy) / denom;
    const double ix = a.ax + t * rx, iy = a.ay + t * ry;
    return std::min({ std::hypot(ix - a.ax, iy - a.ay), std::hypot(ix - a.bx, iy - a.by),
                      std::hypot(ix - b.ax, iy - b.ay), std::hypot(ix - b.bx, iy - b.by) });
}

}  // namespace iprtest
