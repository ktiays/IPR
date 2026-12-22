//
//  Created by ktiays on 2026/10/2.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Layer.h"
#include <cmath>

namespace ipr::rendering {

/// How a layer's geometry transform maps its plane. Only the terms that act on points at z = 0 count, as in `projection`.
enum class TransformClass {
    /// The identity matrix.
    Identity,
    /// An axis-aligned scale with positive finite factors and a translation: axis-aligned
    /// rectangles map to axis-aligned rectangles.
    Rectilinear,
    /// Everything else: rotation, skew, reflection, perspective and degenerate scales.
    Projected,
};

/// The largest off-diagonal term treated as zero. Transforms computed from converted points (the
/// lens portal's) carry floating-point residue there, about 1e-13 for coordinates near 1000
/// points; treating 1e-9 as zero moves a point at most 1e-5 points across 10 000 points. The
/// perspective terms are set only explicitly and must be exact.
inline constexpr double rectilinearResidue = 1e-9;

inline TransformClass transformClass(const Transform3D &transform) {
    if (transform == Transform3D{}) {
        return TransformClass::Identity;
    }
    const bool axisAligned = std::abs(transform.m12) <= rectilinearResidue && std::abs(transform.m21) <= rectilinearResidue;
    const bool affine = transform.m14 == 0 && transform.m24 == 0 && transform.m44 == 1;
    if (axisAligned && affine && transform.m11 > 0 && transform.m22 > 0) {
        return TransformClass::Rectilinear;
    }
    return TransformClass::Projected;
}

/// Where a layer with a rectilinear geometry transform lies in its superlayer's space: the point
/// `p` of its bounds at `origin + scale × p` per axis. The transform acts about the anchor, as
/// `projection` composes it; off-diagonal residue within `rectilinearResidue` is dropped.
struct RectilinearPlacement {
    Point origin;
    double scaleX = 1;
    double scaleY = 1;
};

/// The placement of an instance with `geometryTransform`, `anchor` (in its bounds) and `position`.
inline RectilinearPlacement
rectilinearPlacement(const Transform3D &geometryTransform, Point anchor, Point position) {
    return {
        {
            position.x - geometryTransform.m11 * anchor.x + geometryTransform.m41,
            position.y - geometryTransform.m22 * anchor.y + geometryTransform.m42
        },
        geometryTransform.m11,
        geometryTransform.m22
    };
}

inline RectilinearPlacement rectilinearPlacement(const Layer &layer) {
    return rectilinearPlacement(layer.geometryTransform(), layer.anchor(), layer.position());
}

} // namespace ipr::rendering
