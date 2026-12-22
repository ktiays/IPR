//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Rendering/ContinuousCorner.h"
#include "Rendering/RenderContentGeometry.h"
#include <limits>

namespace ipr::rendering {

inline std::optional<ProjectionMatrix> inverseClipProjection(const ProjectionMatrix &m) {
    const double d = determinant(m);
    if (d == 0 || !std::isfinite(d)) {
        return std::nullopt;
    }
    ProjectionMatrix result{
        m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
        m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
        m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3]
    };
    for (auto &value : result) {
        value /= d;
        if (!std::isfinite(value)) {
            return std::nullopt;
        }
    }
    return result;
}

/// A positive homogeneous denominator maps the convex local contour to a convex conic.
/// Include quarter-arc endpoints and every stationary horizontal coordinate.
inline std::optional<std::array<double, 2>> projectedCircularClipBounds(const RoundedClip &clip) {
    const auto forward = inverseClipProjection(*clip.projectedToLocal);
    if (!forward) {
        return std::nullopt;
    }
    const auto &m = *forward;
    std::array<double, 2> result{INFINITY, -INFINITY};
    const std::array<Point, 4> signs{{{-1, -1}, {-1, 1}, {1, 1}, {1, -1}}};
    const auto radii = clip.radii.values();
    for (size_t corner = 0; corner < 4; ++corner) {
        const auto sign = signs[corner];
        const double radius = radii[corner];
        const double cx = sign.x * (clip.halfSize.width - radius);
        const double cy = sign.y * (clip.halfSize.height - radius);
        const double a = m[0] * radius, b = m[3] * radius, c = m[0] * cx + m[3] * cy + m[6];
        const double d = m[2] * radius, e = m[5] * radius, f = m[2] * cx + m[5] * cy + m[8];
        const auto include = [&](double x, double y) {
            const double value = (a * x + b * y + c) / (d * x + e * y + f);
            result[0] = std::min(result[0], value);
            result[1] = std::max(result[1], value);
        };
        include(sign.x, 0);
        include(0, sign.y);
        const double cosine = b * f - c * e;
        const double sine = c * d - a * f;
        const double constant = b * d - a * e;
        const double amplitude = std::hypot(cosine, sine);
        if (amplitude > 0 && std::abs(constant) <= amplitude) {
            const double center = std::atan2(sine, cosine);
            const double delta = std::acos(std::clamp(-constant / amplitude, -1.0, 1.0));
            for (double angle : {center - delta, center + delta}) {
                const double x = std::cos(angle), y = std::sin(angle);
                if (x * sign.x >= 0 && y * sign.y >= 0) {
                    include(x, y);
                }
            }
        }
    }
    if (!std::isfinite(result[0]) || !std::isfinite(result[1])) {
        return std::nullopt;
    }
    return result;
}

/// Bound inverse-coordinate rounding over the projected rectangle and transport that error
/// through a conservative forward Jacobian bound. Reject denominators approaching zero.
inline bool projectedClipPrecisionIsValid(const RoundedClip &clip, double scale) {
    const auto &m = *clip.projectedToLocal;
    const auto forward = inverseClipProjection(m);
    if (!forward) {
        return false;
    }
    std::array<double, 3> errors{};
    double minimumW = INFINITY;
    for (const auto &point : *clip.projectedCorners) {
        const double px = point.x / point.z * scale, py = point.y / point.z * scale;
        minimumW = std::min(minimumW, m[2] / scale * px + m[5] / scale * py + m[8]);
        for (size_t row = 0; row < 3; ++row) {
            const double x = m[row] / scale, y = m[row + 3] / scale, offset = m[row + 6];
            const double error = std::abs((float(x) - x) * px) + std::abs((float(y) - y) * py) +
                std::abs(float(offset) - offset) + 4 * std::numeric_limits<float>::epsilon() *
                (std::abs(x * px) + std::abs(y * py) + std::abs(offset));
            errors[row] = std::max(errors[row], error);
        }
    }
    if (!(minimumW > errors[2])) {
        return false;
    }
    const double localError = std::hypot(errors[0] + clip.halfSize.width * errors[2],
        errors[1] + clip.halfSize.height * errors[2]) / (minimumW - errors[2]);
    const auto &f = *forward;
    double forwardW = INFINITY;
    std::array<double, 4> derivative{};
    for (double x : {-clip.halfSize.width, clip.halfSize.width}) {
        for (double y : {-clip.halfSize.height, clip.halfSize.height}) {
            const double w = f[2] * x + f[5] * y + f[8];
            forwardW = std::min(forwardW, w);
            for (size_t row = 0; row < 2; ++row) {
                const double n = f[row] * x + f[row + 3] * y + f[row + 6];
                derivative[row * 2] = std::max(derivative[row * 2], std::abs(f[row] * w - f[2] * n));
                derivative[row * 2 + 1] = std::max(derivative[row * 2 + 1], std::abs(f[row + 3] * w - f[5] * n));
            }
        }
    }
    double squaredNorm = 0;
    for (double value : derivative) {
        squaredNorm += value * value;
    }
    const double errorPixels = localError * std::sqrt(squaredNorm) / (forwardW * forwardW) * scale;
    return forwardW > 0 && std::isfinite(errorPixels) && errorPixels <= 1.0 / 16;
}


/// Bound a projected continuous contour before pixel integration. Extremizing the actual
/// contour avoids integrating a discontinuous empty interval inside its outer rectangle.
inline std::array<double, 2> projectedContinuousClipBounds(const RoundedClip &clip) {
    const auto &m = *clip.projectedToLocal;
    const auto forward = inverseClipProjection(m);
    if (!forward) {
        return {NAN, NAN};
    }
    const double determinant = m[0] * m[4] - m[1] * m[3];
    const Point horizontal{m[4] / determinant, -m[3] / determinant};
    const double offset = (m[3] * m[7] - m[4] * m[6]) / determinant;
    std::array<double, 2> bounds{INFINITY, -INFINITY};
    const std::array<Point, 4> signs{{{-1, -1}, {-1, 1}, {1, 1}, {1, -1}}};
    const auto radii = clip.radii.values();
    for (size_t corner = 0; corner < 4; ++corner) {
        const auto sign = signs[corner];
        const auto blend = clip.blend[corner];
        const double radius = radii[corner];
        const bool circular = blend.x >= 1 && blend.y >= 1;
        const double reach = (circular ? 1.0 : kContinuousCornerExpansion) * radius;
        const auto value = [&](double x) {
            double y = std::sqrt(std::max(0.0, 1 - x * x));
            if (!circular && radius > 0) {
                double low = 0;
                double high = 1;
                for (int iteration = 0; iteration < 40; ++iteration) {
                    y = (low + high) * 0.5;
                    const double ratio = std::min(x, y) / std::max(x, y);
                    const double polynomial = continuousCornerPolynomial(ratio);
                    const double implicit = std::hypot(x, y) - 1.0 / (1.0 - ratio * ratio * polynomial);
                    const double circle = std::hypot(
                        std::max(kContinuousCornerExpansion * x - kContinuousCornerInset, 0.0),
                        std::max(kContinuousCornerExpansion * y - kContinuousCornerInset, 0.0)
                    ) * kContinuousCornerInverseExpansion - kContinuousCornerInverseExpansion;
                    const double weight = y > x ? blend.x : blend.y;
                    if (implicit * (1 - weight) + circle * weight > 0) {
                        high = y;
                    } else {
                        low = y;
                    }
                }
                y = (low + high) * 0.5;
            }
            const double localX = sign.x * (clip.halfSize.width - reach + reach * x);
            const double localY = sign.y * (clip.halfSize.height - reach + reach * y);
            if (m[2] != 0 || m[5] != 0) {
                const auto &f = *forward;
                return (f[0] * localX + f[3] * localY + f[6]) / (f[2] * localX + f[5] * localY + f[8]);
            }
            return horizontal.x * localX + horizontal.y * localY + offset;
        };
        for (double direction : {-1.0, 1.0}) {
            double low = 0;
            double high = 1;
            for (int iteration = 0; iteration < 48; ++iteration) {
                const double first = (2 * low + high) / 3;
                const double second = (low + 2 * high) / 3;
                if (direction * value(first) < direction * value(second)) {
                    low = first;
                } else {
                    high = second;
                }
            }
            for (double point : {0.0, (low + high) * 0.5, 1.0}) {
                const double x = value(point);
                bounds[0] = std::min(bounds[0], x);
                bounds[1] = std::max(bounds[1], x);
            }
        }
    }
    return bounds;
}

} // namespace ipr::rendering
