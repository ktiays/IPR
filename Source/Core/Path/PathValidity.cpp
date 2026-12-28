//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Path/PathValidity.h"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <vector>

#include "Path/ExactInt.h"
#include "RTree/RTree.h"

namespace ipr::polygon {

namespace {

using Clipper2Lib::Path64;
using Clipper2Lib::Paths64;
using Clipper2Lib::Point64;
#if defined(__SIZEOF_INT128__)
using i128 = __int128;
#else
using i128 = ipr::exact::Int128;
#endif

/// An edge in doubled coordinates, so that midpoints are integers.
struct Edge {
    int64_t ax;
    int64_t ay;
    int64_t bx;
    int64_t by;
    uint32_t path;
    uint32_t vertex;
};

int sign(i128 value) {
    return (value > 0) - (value < 0);
}

/// Orientation of `c` relative to the directed line `a → b`: positive when `c` is to the left.
i128 orient(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t cx, int64_t cy) {
    return (i128)(bx - ax) * (i128)(cy - ay) - (i128)(by - ay) * (i128)(cx - ax);
}

/// `p` lies strictly inside the segment `a–b`; requires `p` collinear with it.
bool strictlyInside(const Edge &e, int64_t px, int64_t py) {
    if ((px == e.ax && py == e.ay) || (px == e.bx && py == e.by)) {
        return false;
    }
    const int64_t minX = std::min(e.ax, e.bx);
    const int64_t maxX = std::max(e.ax, e.bx);
    const int64_t minY = std::min(e.ay, e.by);
    const int64_t maxY = std::max(e.ay, e.by);
    return px >= minX && px <= maxX && py >= minY && py <= maxY;
}

/// Projection of a collinear edge onto its dominant axis.
void axisInterval(const Edge &e, bool useX, int64_t &lo, int64_t &hi) {
    const int64_t a = useX ? e.ax : e.ay;
    const int64_t b = useX ? e.bx : e.by;
    lo = std::min(a, b);
    hi = std::max(a, b);
}

/// Removes repeated consecutive vertices and the closing duplicate; returns false when fewer than
/// three distinct vertices remain.
bool normalisePath(Path64 &path) {
    Path64 out;
    out.reserve(path.size());
    for (const Point64 &p : path) {
        if (out.empty() || !(out.back().x == p.x && out.back().y == p.y)) {
            out.push_back(p);
        }
    }
    while (out.size() > 1 && out.front().x == out.back().x && out.front().y == out.back().y) {
        out.pop_back();
    }
    path.swap(out);
    return path.size() >= 3;
}

std::vector<Edge> buildEdges(const Paths64 &paths) {
    std::vector<Edge> edges;
    for (size_t pi = 0; pi < paths.size(); ++pi) {
        const Path64 &path = paths[pi];
        const size_t n = path.size();
        for (size_t vi = 0; vi < n; ++vi) {
            const Point64 &a = path[vi];
            const Point64 &b = path[(vi + 1) % n];
            edges.push_back({ a.x * 2, a.y * 2, b.x * 2, b.y * 2, (uint32_t)pi, (uint32_t)vi });
        }
    }
    return edges;
}

using EdgeTree = RTree<uint32_t, int64_t, 2, double>;

void insertEdges(EdgeTree &tree, const std::vector<Edge> &edges) {
    for (size_t i = 0; i < edges.size(); ++i) {
        const Edge &e = edges[i];
        const int64_t lo[2] = { std::min(e.ax, e.bx), std::min(e.ay, e.by) };
        const int64_t hi[2] = { std::max(e.ax, e.bx), std::max(e.ay, e.by) };
        tree.Insert(lo, hi, (uint32_t)i);
    }
}

/// Step 1: classifies every overlapping pair. Fills `splits` (doubled coordinates) with vertices
/// that lie in an edge's interior. Returns false on a failure, filling the report.
bool classifyPairs(const std::vector<Edge> &edges, const EdgeTree &tree,
                   std::vector<std::vector<Point64>> &splits, ValidityReport &report) {
    for (uint32_t i = 0; i < edges.size(); ++i) {
        const Edge &ei = edges[i];
        const int64_t lo[2] = { std::min(ei.ax, ei.bx), std::min(ei.ay, ei.by) };
        const int64_t hi[2] = { std::max(ei.ax, ei.bx), std::max(ei.ay, ei.by) };
        bool ok = true;
        tree.Search(lo, hi, [&](const uint32_t &j) {
            if (j <= i) {
                return true;
            }
            const Edge &ej = edges[j];
            const i128 o1 = orient(ei.ax, ei.ay, ei.bx, ei.by, ej.ax, ej.ay);
            const i128 o2 = orient(ei.ax, ei.ay, ei.bx, ei.by, ej.bx, ej.by);
            const i128 o3 = orient(ej.ax, ej.ay, ej.bx, ej.by, ei.ax, ei.ay);
            const i128 o4 = orient(ej.ax, ej.ay, ej.bx, ej.by, ei.bx, ei.by);
            auto fail = [&](ValidityFailure failure) {
                report.failure = failure;
                report.pathA = ei.path;
                report.vertexA = ei.vertex;
                report.pathB = ej.path;
                report.vertexB = ej.vertex;
                ok = false;
                return false;
            };
            if (sign(o1) * sign(o2) < 0 && sign(o3) * sign(o4) < 0) {
                return fail(ValidityFailure::ProperCrossing);
            }
            if (o1 == 0 && o2 == 0) {
                // Collinear: the interiors must not overlap. Project onto the dominant axis.
                const bool useX = std::llabs(ei.bx - ei.ax) >= std::llabs(ei.by - ei.ay);
                int64_t loI, hiI, loJ, hiJ;
                axisInterval(ei, useX, loI, hiI);
                axisInterval(ej, useX, loJ, hiJ);
                if (std::max(loI, loJ) < std::min(hiI, hiJ)) {
                    return fail(ValidityFailure::CollinearOverlap);
                }
                return true;
            }
            if (o1 == 0 && strictlyInside(ei, ej.ax, ej.ay)) {
                splits[i].push_back({ ej.ax, ej.ay });
            }
            if (o2 == 0 && strictlyInside(ei, ej.bx, ej.by)) {
                splits[i].push_back({ ej.bx, ej.by });
            }
            if (o3 == 0 && strictlyInside(ej, ei.ax, ei.ay)) {
                splits[j].push_back({ ei.ax, ei.ay });
            }
            if (o4 == 0 && strictlyInside(ej, ei.bx, ei.by)) {
                splits[j].push_back({ ei.bx, ei.by });
            }
            return true;
        });
        if (!ok) {
            return false;
        }
    }
    return true;
}

/// Inserts the split vertices into `paths` (converting from doubled coordinates).
size_t applySplits(Paths64 &paths, const std::vector<Edge> &edges,
                   std::vector<std::vector<Point64>> &splits) {
    size_t inserted = 0;
    // Group split points per (path, vertex) in edge order; edges are listed path by path in order.
    Paths64 out(paths.size());
    size_t edgeIndex = 0;
    for (size_t pi = 0; pi < paths.size(); ++pi) {
        const Path64 &path = paths[pi];
        Path64 &dst = out[pi];
        for (size_t vi = 0; vi < path.size(); ++vi, ++edgeIndex) {
            const Edge &e = edges[edgeIndex];
            dst.push_back(path[vi]);
            std::vector<Point64> &points = splits[edgeIndex];
            if (points.empty()) {
                continue;
            }
            // Order along the edge by the dominant axis, then remove duplicates.
            const bool useX = std::llabs(e.bx - e.ax) >= std::llabs(e.by - e.ay);
            const bool ascending = useX ? (e.bx > e.ax) : (e.by > e.ay);
            std::sort(points.begin(), points.end(), [&](const Point64 &p, const Point64 &q) {
                const int64_t kp = useX ? p.x : p.y;
                const int64_t kq = useX ? q.x : q.y;
                return ascending ? kp < kq : kp > kq;
            });
            for (size_t k = 0; k < points.size(); ++k) {
                if (k > 0 && points[k].x == points[k - 1].x && points[k].y == points[k - 1].y) {
                    continue;
                }
                dst.push_back({ points[k].x / 2, points[k].y / 2 });
                ++inserted;
            }
        }
    }
    paths.swap(out);
    return inserted;
}

/// Step 2: the winding on both sides of edge `i`, evaluated at `m ± ε·n` symbolically.
void sidedWindings(const std::vector<Edge> &edges, const EdgeTree &tree, uint32_t i,
                   int &left, int &right) {
    const Edge &e = edges[i];
    // Midpoint in doubled coordinates is exact.
    const int64_t mx = (e.ax + e.bx) / 2;
    const int64_t my = (e.ay + e.by) / 2;
    // Left normal of a → b is (−dy, dx); its y component decides ties at the ray height.
    const int sigmaLeft = sign((i128)(e.bx - e.ax));
    const int sigmaRight = -sigmaLeft;

    int countLeft = 0;
    int countRight = 0;
    auto crossingFor = [&](const Edge &o, int sigma) -> int {
        auto below = [&](int64_t y) {
            return y < my || (y == my && sigma >= 0);
        };
        if (below(o.ay) == below(o.by)) {
            return 0;
        }
        const bool upward = o.by > o.ay;
        const i128 side = orient(o.ax, o.ay, o.bx, o.by, mx, my);
        // `side` is never zero here: no other edge passes through the midpoint after splitting.
        const bool rightOfM = upward ? (side > 0) : (side < 0);
        if (!rightOfM) {
            return 0;
        }
        return upward ? 1 : -1;
    };

    const int64_t lo[2] = { mx, my };
    const int64_t hi[2] = { std::numeric_limits<int64_t>::max() / 2, my };
    tree.Search(lo, hi, [&](const uint32_t &j) {
        if (j == i) {
            return true;
        }
        const Edge &o = edges[j];
        countLeft += crossingFor(o, sigmaLeft);
        countRight += crossingFor(o, sigmaRight);
        return true;
    });

    // The edge itself: the ray from the left point crosses it when it goes up, from the right
    // point when it goes down. A horizontal edge is never crossed.
    if (e.by > e.ay) {
        countLeft += 1;
    } else if (e.by < e.ay) {
        countRight -= 1;
    }
    left = countLeft;
    right = countRight;
}

}  // namespace

ValidityReport validatePolygons(Paths64 &paths) {
    ValidityReport report;

    // Normalise and range-check.
    Paths64 kept;
    kept.reserve(paths.size());
    for (Path64 &path : paths) {
        if (!normalisePath(path)) {
            ++report.droppedPathCount;
            continue;
        }
        for (const Point64 &p : path) {
            if (std::llabs(p.x) > kValidityCoordinateLimit || std::llabs(p.y) > kValidityCoordinateLimit) {
                report.failure = ValidityFailure::CoordinateRange;
                return report;
            }
        }
        kept.push_back(std::move(path));
    }
    paths.swap(kept);

    // Step 1: pair classification and T-junction splitting.
    std::vector<Edge> edges = buildEdges(paths);
    {
        EdgeTree tree;
        insertEdges(tree, edges);
        std::vector<std::vector<Point64>> splits(edges.size());
        if (!classifyPairs(edges, tree, splits, report)) {
            return report;
        }
        report.splitCount = applySplits(paths, edges, splits);
    }
    if (report.splitCount > 0) {
        edges = buildEdges(paths);
    }

    // Step 2: two-sided winding at every edge.
    EdgeTree tree;
    insertEdges(tree, edges);
    for (uint32_t i = 0; i < edges.size(); ++i) {
        int left = 0;
        int right = 0;
        sidedWindings(edges, tree, i, left, right);
        if (left < 0 || left > 1 || right < 0 || right > 1) {
            report.failure = ValidityFailure::WindingOutOfRange;
            report.pathA = edges[i].path;
            report.vertexA = edges[i].vertex;
            report.windingLeft = left;
            report.windingRight = right;
            return report;
        }
    }
    return report;
}

}  // namespace ipr::polygon
