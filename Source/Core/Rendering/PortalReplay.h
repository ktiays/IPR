//
//  Created by ktiays on 2026/11/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/Projection.h"
#include "Scene/Layer.h"
#include <array>
#include <optional>

namespace ipr {
class PortalLayer;
}

namespace ipr::rendering {

/// Placement of a portal's replay root in portal space: position, anchor point, transform, and
/// opacity applied to the replayed source layer. All other properties come from the source layer.
struct ReplayPlacement {
    Point position;
    /// In the unit square of the source's bounds, as `Layer::anchorPoint`.
    Point anchorPoint;
    /// The row-vector transform about the anchor point, as `Layer::transform`; the source's
    /// horizontal flip still applies before it (`replayGeometryTransform`).
    Transform3D transform;
    double opacity = 1;

    bool operator==(const ReplayPlacement &) const = default;
};

/// What the replay reads from the scene around the portal.
struct PortalReplayScene {
    /// Source bounds corners (origin first, clockwise) mapped from source space into the portal's
    /// superlayer space via the composed planar `ProjectionMatrix`.
    std::array<Point, 4> corners;
    /// The portal's frame transform, its space to its superlayer's; null for a portal without a
    /// superlayer in the scene, which leaves the copy's position, anchor point, and transform
    /// equal to the source's.
    std::optional<ProjectionMatrix> portalFrame;
    /// Cumulative single-precision opacity product of the source's ancestry and the portal's
    /// ancestors (used when `matchesOpacity` is enabled).
    float sourceOpacity = 1;
    float parentsOpacity = 1;
};

/// Computes the replay root's placement for `portal` replaying `source`:
/// - Position is the anchor point interpolated across the source's corner quadrilateral.
/// - `matchesTransform`: derives the replay transform from the mapped corners around the position;
///   otherwise identity.
/// - `matchesPosition`: maps the position out of the portal's frame transform; otherwise centres
///   the replay at anchor point (0.5, 0.5) on `portal.bounds.size * portal.anchorPoint`.
/// - `matchesOpacity`: source opacity divided by portal ancestor opacity, clamped to [0, 1] and
///   quantized to an 8-bit byte; otherwise 1.
ReplayPlacement
portalReplayPlacement(const PortalLayer &portal, const Layer &source, const PortalReplayScene &scene);

/// The geometry transform the replay root is drawn with: the placement's transform with the source's
/// horizontal flip applied before it about the placement's anchor point, matching `Layer::geometryTransform`.
Transform3D replayGeometryTransform(const Layer &source, const ReplayPlacement &placement);

/// `Layer::anchor` for the replay root: the placement's anchor point in the source's bounds.
Point replayAnchor(const Layer &source, const ReplayPlacement &placement);

/// `Layer::layoutOrigin` for the replay root.
Point replayLayoutOrigin(const Layer &source, const ReplayPlacement &placement);

} // namespace ipr::rendering
