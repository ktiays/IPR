//
//  Created by ktiays on 2026/9/25.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RectGeometry.h"
#include <algorithm>
#include <cmath>
#include <optional>

namespace ipr::rendering {

inline constexpr double kSourceSurfaceGranularity = 64;

/// The modeled allocation of a source surface covering `pixels`: the width and height rounded up
/// independently to the granularity. Empty when either dimension is not positive.
inline Size sourceSurfaceSize(Size pixels) {
    if (!(pixels.width > 0) || !(pixels.height > 0) || !std::isfinite(pixels.width) || !std::isfinite(pixels.height)) {
        return {};
    }
    return {std::ceil(pixels.width / kSourceSurfaceGranularity) * kSourceSurfaceGranularity,
        std::ceil(pixels.height / kSourceSurfaceGranularity) * kSourceSurfaceGranularity};
}

/// The region a source surface covers, in capture-target pixels: `targetRect` (points in the
/// capture target) snapped outward to pixels and clipped to the target. Nothing when the clip is empty.
inline std::optional<Rect> sourceSurfaceRegion(Rect targetRect, Size targetPixels, double scale) {
    if (!hasExtent(targetRect) || !std::isfinite(scale) || !(scale > 0)) {
        return std::nullopt;
    }
    const Rect region = standardized(targetRect);
    const double minX = std::max(0.0, std::floor(region.origin.x * scale));
    const double minY = std::max(0.0, std::floor(region.origin.y * scale));
    const double maxX = std::min(targetPixels.width, std::ceil((region.origin.x + region.size.width) * scale));
    const double maxY = std::min(targetPixels.height, std::ceil((region.origin.y + region.size.height) * scale));
    if (!(maxX - minX >= 1) || !(maxY - minY >= 1)) {
        return std::nullopt;
    }
    return Rect{minX, minY, maxX - minX, maxY - minY};
}

/// A backdrop's source surface region: its raster rect grown by the capture margin (not by filter
/// support), moved into the capture target by `offset` points.
inline std::optional<Rect> sourceSurfaceRegion(Rect rasterRect, double marginWidth, Point offset, Size targetPixels, double scale) {
    if (!hasExtent(rasterRect) || !std::isfinite(marginWidth)) {
        return std::nullopt;
    }
    const Rect region = standardized(rasterRect);
    const double margin = std::max(0.0, marginWidth);
    return sourceSurfaceRegion(Rect{region.origin.x - margin + offset.x, region.origin.y - margin + offset.y,
        region.size.width + 2 * margin, region.size.height + 2 * margin}, targetPixels, scale);
}

inline constexpr double kSourceSurfaceAnisotropyTolerance = 0.01;

/// The part of the mapping from a draw list's points to its capture target's points that the
/// source surface follows: a translation and an axis-aligned, nearly uniform scale, as an
/// ancestor's lift applies. A rotation, shear, perspective or clearly nonuniform scale has no such
/// mapping; its descendants keep the surface of their own capture.
struct SourceSurfaceMapping {
    Point offset;
    double scaleX = 1;
    double scaleY = 1;

    Rect apply(Rect rect) const {
        const Rect region = standardized(rect);
        return {offset.x + scaleX * region.origin.x, offset.y + scaleY * region.origin.y,
            scaleX * region.size.width, scaleY * region.size.height};
    }

    /// The mapping of a nested list drawn at `origin` in this list.
    SourceSurfaceMapping translated(Point origin) const {
        return {{offset.x + scaleX * origin.x, offset.y + scaleY * origin.y}, scaleX, scaleY};
    }

    /// The mapping of a projected list whose points map to `origin + projection(point)` in this
    /// list. `projection` is a 3 × 3 homogeneous matrix in column order (m00, m01, m02, m10, ...).
    std::optional<SourceSurfaceMapping> projected(Point origin, const double (&projection)[9]) const {
        const double a = projection[0];
        const double b = projection[1];
        const double p = projection[2];
        const double c = projection[3];
        const double d = projection[4];
        const double q = projection[5];
        const double w = projection[8];
        const double tolerance = 1e-9 * std::max({1.0, std::abs(a), std::abs(d)});
        if (!(a > 0) || !(d > 0) || !std::isfinite(a) || !std::isfinite(d) ||
            std::abs(a - d) > kSourceSurfaceAnisotropyTolerance * std::max(a, d) ||
            std::abs(b) > tolerance || std::abs(c) > tolerance ||
            std::abs(p) > 1e-12 || std::abs(q) > 1e-12 || std::abs(w - 1) > 1e-12) {
            return std::nullopt;
        }
        return SourceSurfaceMapping{{offset.x + scaleX * (origin.x + projection[6]), offset.y + scaleY * (origin.y + projection[7])},
            scaleX * a, scaleY * d};
    }
};

/// The smallest rect containing both regions.
inline Rect sourceSurfaceUnion(Rect a, Rect b) {
    const double minX = std::min(a.origin.x, b.origin.x);
    const double minY = std::min(a.origin.y, b.origin.y);
    const double maxX = std::max(a.origin.x + a.size.width, b.origin.x + b.size.width);
    const double maxY = std::max(a.origin.y + a.size.height, b.origin.y + b.size.height);
    return {minX, minY, maxX - minX, maxY - minY};
}

} // namespace ipr::rendering
