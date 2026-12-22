//
//  Created by ktiays on 2026/10/2.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Layer.h"
#include <cmath>

namespace ipr::rendering {

/// How a render context's layer points map to its target's points: a translation and a positive
/// scale per axis. A sublayer's space is the
/// mapping translated to the sublayer's origin; an axis-aligned rectangle maps to an axis-aligned
/// rectangle. A coordinate maps as `offset + scale × (origin + value)`. While the scales are 1,
/// translations fold into `offset` and `origin` stays zero, so a coordinate maps to the bytes
/// adding the offset gives. Under a scale, sublayer translations accumulate in `origin`, in
/// the scaled space's points, so edges that sublayers share there map to the same target point.
struct ContextMapping {
    /// The target point of the scaled space's origin.
    Point offset;
    double scaleX = 1;
    double scaleY = 1;
    /// The layer space's origin in the scaled space's points; zero while the scales are 1.
    Point origin;

    static ContextMapping translation(Point offset) {
        return {offset, 1, 1, {}};
    }

    bool isTranslation() const {
        return scaleX == 1 && scaleY == 1;
    }

    double mapX(double x) const {
        return offset.x + scaleX * (origin.x + x);
    }

    double mapY(double y) const {
        return offset.y + scaleY * (origin.y + y);
    }

    Point apply(Point point) const {
        return {mapX(point.x), mapY(point.y)};
    }

    /// A translation maps the rectangle's origin and keeps its size; a scale maps its edges, so
    /// rectangles that share an edge keep sharing it.
    Rect apply(Rect rect) const {
        if (isTranslation()) {
            return {mapX(rect.origin.x), mapY(rect.origin.y), rect.size.width, rect.size.height};
        }
        const double x0 = mapX(rect.origin.x);
        const double y0 = mapY(rect.origin.y);
        return {x0, y0, mapX(rect.origin.x + rect.size.width) - x0, mapY(rect.origin.y + rect.size.height) - y0};
    }

    /// The layer-space rectangle that maps to `rect`.
    Rect inverse(Rect rect) const {
        return {(rect.origin.x - offset.x) / scaleX - origin.x, (rect.origin.y - offset.y) / scaleY - origin.y,
            rect.size.width / scaleX, rect.size.height / scaleY};
    }

    /// The mapping of a space whose origin lies at `point` in this one.
    ContextMapping translated(Point point) const {
        if (isTranslation()) {
            return {apply(point), 1, 1, {}};
        }
        return {offset, scaleX, scaleY, {origin.x + point.x, origin.y + point.y}};
    }

    static constexpr double unitScaleTolerance = 1e-5;

    static double snapUnitScale(double scale) {
        return std::fabs(scale - 1.0) <= unitScaleTolerance ? 1.0 : scale;
    }

    /// The mapping of a space whose origin lies at `point` in this one and whose axes are scaled
    /// by `x` and `y` relative to it.
    ContextMapping transformed(Point point, double x, double y) const {
        return {apply(point), snapUnitScale(scaleX * x), snapUnitScale(scaleY * y), {}};
    }

    /// This mapping followed by a translation by `delta` in the target's points: for a target whose
    /// origin lies at `delta` in an enclosing one. Under a translation it equals `translated(delta)`.
    ContextMapping offsetBy(Point delta) const {
        return {{offset.x + delta.x, offset.y + delta.y}, scaleX, scaleY, origin};
    }

    /// The mapping of `inner`'s points through `inner` and then this mapping.
    ContextMapping concatenating(const ContextMapping &inner) const {
        return {apply(inner.apply(Point{0, 0})), snapUnitScale(scaleX * inner.scaleX),
            snapUnitScale(scaleY * inner.scaleY), {}};
    }

    bool operator==(const ContextMapping &other) const = default;
};

} // namespace ipr::rendering
