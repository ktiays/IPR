//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Layer.h"
#include <cfloat>
#include <cmath>
#include <optional>

namespace ipr::rendering {

/// The same rect with a non-negative size.
inline Rect standardized(const Rect &rect) {
    return {
        std::fmin(rect.origin.x, rect.origin.x + rect.size.width),
        std::fmin(rect.origin.y, rect.origin.y + rect.size.height),
        std::fabs(rect.size.width),
        std::fabs(rect.size.height),
    };
}

/// A finite rect with area can cover pixels; anything else draws nothing.
inline bool hasExtent(const Rect &rect) {
    return std::isfinite(rect.origin.x) && std::isfinite(rect.origin.y) &&
        std::isfinite(rect.size.width) && std::isfinite(rect.size.height) &&
        rect.size.width != 0 && rect.size.height != 0;
}

/// Conservative read footprint including filter support and capture pixel alignment.
inline std::optional<Rect> captureReadBounds(Rect region, double margin, double scale) {
    if (!hasExtent(region) || !std::isfinite(margin) || margin < 0 ||
        !std::isfinite(scale) || !(scale > 0)) {
        return std::nullopt;
    }
    region = standardized(region);
    const double x0 = std::floor((region.origin.x - margin) * scale) / scale;
    const double y0 = std::floor((region.origin.y - margin) * scale) / scale;
    const double x1 = std::ceil((region.origin.x + region.size.width + margin) * scale) / scale;
    const double y1 = std::ceil((region.origin.y + region.size.height + margin) * scale) / scale;
    const Rect read{x0, y0, x1 - x0, y1 - y0};
    return hasExtent(read) ? std::optional<Rect>(read) : std::nullopt;
}

/// True when two rects share area. Edge-adjacent rects do not: coverage is decided at pixel
/// centres, so quads that only touch can never both cover the same pixel.
inline bool overlaps(const Rect &a, const Rect &b) {
    if (!hasExtent(a) || !hasExtent(b)) {
        return false;
    }
    const Rect p = standardized(a);
    const Rect q = standardized(b);
    return p.origin.x + p.size.width > q.origin.x && q.origin.x + q.size.width > p.origin.x &&
        p.origin.y + p.size.height > q.origin.y && q.origin.y + q.size.height > p.origin.y;
}

/// The overlap of two rects, or none when they share no area.
inline std::optional<Rect> intersection(const Rect &a, const Rect &b) {
    const Rect p = standardized(a);
    const Rect q = standardized(b);
    const double x0 = std::fmax(p.origin.x, q.origin.x);
    const double y0 = std::fmax(p.origin.y, q.origin.y);
    const double x1 = std::fmin(p.origin.x + p.size.width, q.origin.x + q.size.width);
    const double y1 = std::fmin(p.origin.y + p.size.height, q.origin.y + q.size.height);
    if (!(x1 > x0) || !(y1 > y0)) {
        return std::nullopt;
    }
    return Rect{x0, y0, x1 - x0, y1 - y0};
}

/// The smallest rect containing both; `a` alone when it is the only one.
inline Rect united(const std::optional<Rect> &a, const Rect &b) {
    if (!a) {
        return standardized(b);
    }
    const Rect p = standardized(*a);
    const Rect q = standardized(b);
    const double x = std::fmin(p.origin.x, q.origin.x);
    const double y = std::fmin(p.origin.y, q.origin.y);
    return {x, y, std::fmax(p.origin.x + p.size.width, q.origin.x + q.size.width) - x,
        std::fmax(p.origin.y + p.size.height, q.origin.y + q.size.height) - y};
}

// MARK: - Null, infinite, and standardized rectangle operations

/// The sentinel null rectangle (positive infinity origin, zero size).
inline Rect nullRect() {
    return {INFINITY, INFINITY, 0, 0};
}

/// True when the rectangle has positive infinity on either origin axis.
inline bool isNullRect(const Rect &rect) {
    return rect.origin.x == INFINITY || rect.origin.y == INFINITY;
}

/// The unbounded rectangle containing every finite rectangle.
inline Rect infiniteRect() {
    return {-DBL_MAX / 2, -DBL_MAX / 2, DBL_MAX, DBL_MAX};
}

/// True when `rect` equals `infiniteRect()`.
inline bool isInfiniteRect(const Rect &rect) {
    return rect.origin.x == -DBL_MAX / 2 && rect.origin.y == -DBL_MAX / 2 && rect.size.width == DBL_MAX &&
        rect.size.height == DBL_MAX;
}

/// Returns the standardized rectangle translated by `(dx, dy)`; null rectangles stay null.
inline Rect offsetRect(const Rect &rect, double dx, double dy) {
    if (isNullRect(rect)) {
        return rect;
    }
    Rect moved = standardized(rect);
    moved.origin.x += dx;
    moved.origin.y += dy;
    return moved;
}

/// Returns the smallest rectangle containing both standardized rectangles, or the other when one is null.
inline Rect unionRects(const Rect &a, const Rect &b) {
    if (isNullRect(a)) {
        return b;
    }
    if (isNullRect(b)) {
        return a;
    }
    const Rect p = standardized(a);
    const Rect q = standardized(b);
    const double x0 = std::fmin(p.origin.x, q.origin.x);
    const double y0 = std::fmin(p.origin.y, q.origin.y);
    const double x1 = std::fmax(p.origin.x + p.size.width, q.origin.x + q.size.width);
    const double y1 = std::fmax(p.origin.y + p.size.height, q.origin.y + q.size.height);
    return {x0, y0, x1 - x0, y1 - y0};
}

/// Returns the standardized rectangle inset by `(dx, dy)` on each side, or `nullRect()` if inverted.
inline Rect insetRect(const Rect &rect, double dx, double dy) {
    if (isNullRect(rect)) {
        return rect;
    }
    Rect result = standardized(rect);
    result.origin.x += dx;
    result.origin.y += dy;
    result.size.width -= 2 * dx;
    result.size.height -= 2 * dy;
    if (result.size.width < 0 || result.size.height < 0) {
        return nullRect();
    }
    return result;
}

/// True for a null rectangle or one with zero width or zero height.
inline bool isEmptyRect(const Rect &rect) {
    return isNullRect(rect) || rect.size.width == 0 || rect.size.height == 0;
}

/// Minimum and maximum edges of the standardized rectangle.
inline double rectMinX(const Rect &rect) {
    return standardized(rect).origin.x;
}

inline double rectMaxX(const Rect &rect) {
    const Rect value = standardized(rect);
    return value.origin.x + value.size.width;
}

inline double rectMinY(const Rect &rect) {
    return standardized(rect).origin.y;
}

inline double rectMaxY(const Rect &rect) {
    const Rect value = standardized(rect);
    return value.origin.y + value.size.height;
}

/// Returns the overlap of two standardized rectangles, or `nullRect()` if either is null or disjoint.
inline Rect intersectRects(const Rect &a, const Rect &b) {
    if (isNullRect(a) || isNullRect(b)) {
        return nullRect();
    }
    const Rect p = standardized(a);
    const Rect q = standardized(b);
    const double x0 = std::fmax(p.origin.x, q.origin.x);
    const double y0 = std::fmax(p.origin.y, q.origin.y);
    const double x1 = std::fmin(p.origin.x + p.size.width, q.origin.x + q.size.width);
    const double y1 = std::fmin(p.origin.y + p.size.height, q.origin.y + q.size.height);
    const double width = x1 - x0;
    const double height = y1 - y0;
    if (!(width >= 0) || !(height >= 0)) {
        return nullRect();
    }
    return {x0, y0, width, height};
}

} // namespace ipr::rendering
