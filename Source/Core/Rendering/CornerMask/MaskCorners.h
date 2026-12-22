//
//  Created by ktiays on 2026/10/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/ContextMapping.h"
#include "Scene/Layer.h"
#include <array>
#include <optional>

namespace ipr::rendering {

struct CornerMaskPoint {
    float x = 0;
    float y = 0;
    bool operator==(const CornerMaskPoint &) const = default;
};

struct MaskCornersInput {
    Rect bounds;
    /// Axis-aligned transform from local points to destination pixels, including Y orientation.
    AffineTransform transform;
    Rect destinationClip;
    float radius = 0;
    /// Corner order: TL, TR, BL, BR. Presence selects the per-corner array path,
    /// even when every pair is equal. Scalar corner radii expand to uniform XY pairs.
    std::optional<std::array<Size, 4>> radii;
    uint8_t enabledCorners = 15;
    CornerCurve curve = CornerCurve::Circular;
};

struct MaskCorner {
    bool skipped = true;
    CornerMaskPoint origin;
    /// Integer destination pixels, before the capture's one-pixel expansion.
    Rect capture;
    /// Packed fallback only. Attachment-backed captures retain destination coordinates.
    Point atlasOrigin;
    /// finish's direct branch duplicates this vertex from its successor; the
    /// two-draw fallback uses the complete quad and matching interpolants.
    uint8_t innerVertex = 0;
    std::array<CornerMaskPoint, 4> vertices;
    std::array<CornerMaskPoint, 4> circleTexcoords;
};

struct MaskCorners {
    std::array<CornerMaskPoint, 4> base;
    std::array<MaskCorner, 4> corners;
    Size captureSize;
    Size atlasSize;
    CornerMaskPoint blend;
    bool continuous = false;
    /// Per-corner array path: clamps interpolated corner coordinates to [-1, 0] before evaluating coverage.
    bool clampsCoordinates = false;

    static std::optional<MaskCorners> begin(const MaskCornersInput &input);

    bool empty() const;
};

/// A rounded-clip layer's begin inputs, with `transform` from its bounds to the points of the draw
/// list `mapping` targets. Uniform scalar radii use the float branch; explicit per-corner radii
/// keep the array branch. `destinationClip` is left unbounded.
std::optional<MaskCornersInput> maskCornersInputOfLayer(const Layer &layer, const ContextMapping &mapping);

/// `input`, whose transform targets a draw list's points, for a destination that draws the list at
/// `translation` points, `renderScale` pixels per point and whose texels start at `surfaceOrigin`,
/// clipped to `clip` in those texels.
MaskCornersInput maskCornersInputInPixels(
    MaskCornersInput input,
    Point translation,
    double renderScale,
    Point surfaceOrigin,
    Rect clip
);

} // namespace ipr::rendering
