//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SurfaceCache.h"
#include <cstdint>
#include <span>
#include <vector>

namespace ipr::rendering {

/// Pixels an update must redraw in frame pixel space, stored as a list of integer rectangles.
/// Invalid rectangles are unioned into the region and collapsed to their bounding box once the
/// count exceeds `kMaxRects`.
///
/// Rectangles contained in one already held are dropped and a new rectangle replaces the ones it
/// contains; others may overlap, so `rectArea` can count a pixel more than once.
class DamageRegion {
public:
    /// The most rectangles the region holds before it collapses to their bounding rectangle.
    static constexpr size_t kMaxRects = 64;

    void add(PixelBounds rect);
    void add(const DamageRegion &other);
    /// Keeps only what lies inside `bounds`.
    void intersect(PixelBounds bounds);
    void clear();

    bool isEmpty() const { return rects_.empty(); }
    /// Whether the region collapsed to one bounding rectangle.
    bool collapsed() const { return collapsed_; }
    std::span<const PixelBounds> rects() const { return rects_; }
    /// The bounding rectangle of the region; empty when the region is.
    PixelBounds boundingBox() const;
    /// The summed area of the rectangles.
    uint64_t rectArea() const;
    /// Whether some rectangle of the region intersects `rect`.
    bool intersects(PixelBounds rect) const;

private:
    std::vector<PixelBounds> rects_;
    bool collapsed_ = false;
};

/// Whether `rect` covers no pixel.
inline bool isEmptyPixelBounds(PixelBounds rect) {
    return rect.width <= 0 || rect.height <= 0;
}

/// The smallest rectangle containing both; either may be empty.
PixelBounds unitedPixelBounds(PixelBounds a, PixelBounds b);

/// The intersection of the two; empty when they do not overlap.
PixelBounds intersectedPixelBounds(PixelBounds a, PixelBounds b);

/// Whether `outer` contains `inner`; an empty `inner` is contained in anything.
bool containsPixelBounds(PixelBounds outer, PixelBounds inner);

} // namespace ipr::rendering
