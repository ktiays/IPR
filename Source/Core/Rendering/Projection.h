//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Layer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace ipr::rendering {

using ProjectionMatrix = std::array<double, 9>; // Column-major homogeneous matrix.

enum class ProjectionBoundsKind { Empty, Finite, Unbounded };
struct ProjectionBounds {
    ProjectionBoundsKind kind = ProjectionBoundsKind::Empty;
    Rect rect;
};

inline ProjectionMatrix translation(double x, double y) {
    return {1, 0, 0, 0, 1, 0, x, y, 1};
}

inline ProjectionMatrix multiply(const ProjectionMatrix &a, const ProjectionMatrix &b) {
    ProjectionMatrix result;
    for (size_t column = 0; column < 3; ++column) {
        for (size_t row = 0; row < 3; ++row) {
            result[column * 3 + row] = a[row] * b[column * 3] +
                a[3 + row] * b[column * 3 + 1] + a[6 + row] * b[column * 3 + 2];
        }
    }
    return result;
}

/// Computes the matrix product `a * b` using fused multiply-add column linear combinations for
/// consistent rounding across platforms.
inline ProjectionMatrix fusedMultiply(const ProjectionMatrix &a, const ProjectionMatrix &b) {
    ProjectionMatrix result;
    for (size_t column = 0; column < 3; ++column) {
        const double x = b[column * 3];
        const double y = b[column * 3 + 1];
        const double z = b[column * 3 + 2];
        for (size_t row = 0; row < 3; ++row) {
            result[column * 3 + row] = std::fma(a[6 + row], z, std::fma(a[3 + row], y, a[row] * x));
        }
    }
    return result;
}

/// Computes the 3x3 matrix inverse via fused cofactor differences and determinant expansion along
/// the first column.
inline ProjectionMatrix fusedInverse(const ProjectionMatrix &m) {
    const double a0 = m[0], a1 = m[1], a2 = m[2];
    const double b0 = m[3], b1 = m[4], b2 = m[5];
    const double c0 = m[6], c1 = m[7], c2 = m[8];
    const double r00 = std::fma(b1, c2, -(b2 * c1));
    const double a2c1 = a2 * c1;
    const double cofactor = std::fma(a1, c2, -a2c1);
    const double r01 = std::fma(-a1, c2, a2c1);
    const double r02 = std::fma(a1, b2, -(a2 * b1));
    const double r10 = std::fma(-b0, c2, b2 * c0);
    const double r11 = std::fma(a0, c2, -(a2 * c0));
    const double r12 = std::fma(-a0, b2, a2 * b0);
    const double r20 = std::fma(b0, c1, -(b1 * c0));
    const double r21 = std::fma(-a0, c1, a1 * c0);
    const double r22 = std::fma(a0, b1, -(a1 * b0));
    double det = std::fma(a0, r00, -(b0 * cofactor));
    det = std::fma(c0, r02, det);
    const double scale = 1.0 / det;
    return {r00 * scale, r01 * scale, r02 * scale, r10 * scale, r11 * scale, r12 * scale, r20 * scale, r21 * scale, r22 * scale};
}

// Layer transforms use row vectors; projection uses column vectors with each layer at z=0.
inline ProjectionMatrix projection(const Transform3D &transform, Point anchor, Point position) {
    const ProjectionMatrix matrix{
        transform.m11, transform.m12, transform.m14,
        transform.m21, transform.m22, transform.m24,
        transform.m41, transform.m42, transform.m44
    };
    return multiply(multiply(translation(position.x, position.y), matrix), translation(-anchor.x, -anchor.y));
}

inline double determinant(const ProjectionMatrix &m) {
    return m[0] * (m[4] * m[8] - m[5] * m[7]) +
        m[1] * (m[5] * m[6] - m[3] * m[8]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
}

struct HomogeneousPoint {
    double x;
    double y;
    double z;
};

inline double minX(Rect rect) { return rect.size.width < 0 ? rect.origin.x + rect.size.width : rect.origin.x; }
inline double minY(Rect rect) { return rect.size.height < 0 ? rect.origin.y + rect.size.height : rect.origin.y; }
inline double maxX(Rect rect) { return rect.size.width < 0 ? rect.origin.x : rect.origin.x + rect.size.width; }
inline double maxY(Rect rect) { return rect.size.height < 0 ? rect.origin.y : rect.origin.y + rect.size.height; }

inline std::vector<HomogeneousPoint> corners(Rect rect, const ProjectionMatrix &m) {
    auto transform = [&](double x, double y) {
        return HomogeneousPoint{m[0] * x + m[3] * y + m[6],
            m[1] * x + m[4] * y + m[7], m[2] * x + m[5] * y + m[8]};
    };
    return {transform(minX(rect), minY(rect)), transform(maxX(rect), minY(rect)),
        transform(maxX(rect), maxY(rect)), transform(minX(rect), maxY(rect))};
}

inline ProjectionBounds envelope(const std::vector<HomogeneousPoint> &points) {
    if (points.empty()) {
        return {};
    }
    double x0 = INFINITY;
    double y0 = INFINITY;
    double x1 = -INFINITY;
    double y1 = -INFINITY;
    for (auto p : points) {
        const double x = p.x / p.z;
        const double y = p.y / p.z;
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, x);
        y1 = std::max(y1, y);
    }
    return {ProjectionBoundsKind::Finite, {x0, y0, x1 - x0, y1 - y0}};
}

inline ProjectionBounds projectedBounds(ProjectionBounds bounds, const ProjectionMatrix &matrix) {
    if (bounds.kind == ProjectionBoundsKind::Empty || determinant(matrix) == 0) {
        return {};
    }
    if (bounds.kind == ProjectionBoundsKind::Unbounded) {
        return bounds;
    }
    auto points = corners(bounds.rect, matrix);
    bool front = false;
    bool back = false;
    for (auto p : points) {
        front |= p.z > 0;
        back |= p.z <= 0;
    }
    if (!front) {
        return {};
    }
    if (back) {
        return {ProjectionBoundsKind::Unbounded, {}};
    }
    return envelope(points);
}

inline ProjectionBounds frameForLayer(const Layer &layer, ProjectionBounds inputBounds) {
    const auto &bounds = layer.bounds();
    const auto position = layer.position();
    const auto anchor = layer.anchorPoint();
    if (layer.geometryTransform() == Transform3D()) {
        return {ProjectionBoundsKind::Finite, {position.x - bounds.size.width * anchor.x,
            position.y - bounds.size.height * anchor.y, bounds.size.width, bounds.size.height}};
    }
    return projectedBounds(inputBounds, projection(layer.geometryTransform(), layer.anchor(), position));
}

inline ProjectionBounds frameForLayer(const Layer &layer) {
    return frameForLayer(layer, {ProjectionBoundsKind::Finite, layer.bounds()});
}

// Clip in homogeneous coordinates before dividing by z. Keep the existing eye threshold.
inline ProjectionBounds visibleBounds(ProjectionBounds bounds, const ProjectionMatrix &matrix, ProjectionBounds clip) {
    if (bounds.kind != ProjectionBoundsKind::Finite || determinant(matrix) == 0) {
        return {};
    }
    auto points = corners(bounds.rect, matrix);
    auto cut = [&](auto distance) {
        std::vector<HomogeneousPoint> output;
        if (points.empty()) {
            return;
        }
        auto a = points.back();
        double da = distance(a);
        for (auto b : points) {
            const double db = distance(b);
            if ((da >= 0) != (db >= 0)) {
                const double t = da / (da - db);
                output.push_back({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t});
            }
            if (db >= 0) {
                output.push_back(b);
            }
            a = b;
            da = db;
        }
        points = std::move(output);
    };
    cut([](HomogeneousPoint p) { return p.z - 1e-6; });
    if (clip.kind != ProjectionBoundsKind::Unbounded) {
        if (clip.kind == ProjectionBoundsKind::Empty) {
            return {};
        }
        cut([&](HomogeneousPoint p) { return p.x - minX(clip.rect) * p.z; });
        cut([&](HomogeneousPoint p) { return maxX(clip.rect) * p.z - p.x; });
        cut([&](HomogeneousPoint p) { return p.y - minY(clip.rect) * p.z; });
        cut([&](HomogeneousPoint p) { return maxY(clip.rect) * p.z - p.y; });
    }
    return envelope(points);
}

} // namespace ipr::rendering
