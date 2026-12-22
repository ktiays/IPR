//
//  Created by ktiays on 2026/11/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/PortalReplay.h"
#include "Rendering/TransformClass.h"
#include "Scene/PortalLayer.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ipr::rendering {

namespace {

constexpr double kTolerance = 1e-6;

Transform3D cornerMatrix(const std::array<Point, 4> &corners, Point size, Point origin) {
    const Point p0 = corners[0];
    const Point p1 = corners[1];
    const Point p2 = corners[2];
    const Point p3 = corners[3];
    const double dx = (p2.x - (p1.x + p3.x)) + p0.x;
    const double dy = (p2.y - (p1.y + p3.y)) + p0.y;
    double e1x;
    double e1y;
    double e2x;
    double e2y;
    double g;
    double h;
    if (std::fabs(dx) < kTolerance && std::fabs(dy) < kTolerance) {
        e1x = p1.x - p0.x;
        e1y = p1.y - p0.y;
        e2x = p2.x - p1.x;
        e2y = p2.y - p1.y;
        g = 0.0;
        h = 0.0;
    } else {
        const double dx1 = p1.x - p2.x;
        const double dy1 = p1.y - p2.y;
        const double dx2 = p3.x - p2.x;
        const double dy2 = p3.y - p2.y;
        const double denominator = dy2 * dx1 - dx2 * dy1;
        g = (dy2 * dx - dy * dx2) / denominator;
        h = (dx1 * dy - dx * dy1) / denominator;
        e1x = p1.x * g + (p1.x - p0.x);
        e1y = p1.y * g + (p1.y - p0.y);
        e2x = p3.x * h + (p3.x - p0.x);
        e2y = p3.y * h + (p3.y - p0.y);
    }
    Transform3D result;
    if (size.x == 0.0) {
        result.m11 = 1.0;
        result.m12 = 0.0;
        result.m13 = 0.0;
        result.m14 = 0.0;
    } else {
        result.m11 = e1x / size.x;
        result.m12 = e1y / size.x;
        result.m13 = 0.0;
        result.m14 = g / size.x;
    }
    if (size.y == 0.0) {
        result.m21 = 0.0;
        result.m22 = 1.0;
        result.m24 = 0.0;
    } else {
        result.m21 = e2x / size.y;
        result.m22 = e2y / size.y;
        result.m24 = h / size.y;
    }
    result.m23 = 0.0;
    result.m31 = 0.0;
    result.m32 = 0.0;
    result.m33 = 1.0;
    result.m34 = 0.0;
    result.m41 = p0.x + e1x * origin.x + e2x * origin.y;
    result.m42 = p0.y + e1y * origin.x + e2y * origin.y;
    result.m43 = 0.0;
    result.m44 = 1.0 + g * origin.x + h * origin.y;
    return result;
}

Point applyInverse(const ProjectionMatrix &inverse, Point point) {
    const double w = inverse[2] * point.x + inverse[5] * point.y + inverse[8];
    const double factor = std::fabs(w - 1.0) < kTolerance ? 1.0 : (w > 0.0 ? 1.0 / w : INFINITY);
    return {
        (inverse[0] * point.x + inverse[3] * point.y + inverse[6]) * factor,
        (inverse[1] * point.x + inverse[4] * point.y + inverse[7]) * factor,
    };
}

bool withinResidueOfIdentity(const Transform3D &transform) {
    const auto entries = transform.values();
    const auto identity = Transform3D::identity.values();
    for (size_t index = 0; index < 16; ++index) {
        if (!(std::fabs(entries[index] - identity[index]) <= rectilinearResidue)) {
            return false;
        }
    }
    return true;
}

bool isTranslation(const ProjectionMatrix &m) {
    return m[0] == 1 && m[1] == 0 && m[2] == 0 && m[3] == 0 && m[4] == 1 && m[5] == 0 && m[8] == 1;
}

} // namespace

ReplayPlacement
portalReplayPlacement(const PortalLayer &portal, const Layer &source, const PortalReplayScene &scene) {
    // Default to the source layer's placement; a portal without a superlayer frame keeps it unchanged.
    ReplayPlacement placement{source.position(), source.anchorPoint(), source.transform(), 1};
    if (scene.portalFrame) {
        const auto &corners = scene.corners;
        const Point anchor = source.anchorPoint();
        // Bilinearly interpolate the anchor point within the corners' quadrilateral.
        const Point top{
            corners[0].x + (corners[1].x - corners[0].x) * anchor.x,
            corners[0].y + (corners[1].y - corners[0].y) * anchor.x,
        };
        const Point bottom{
            corners[3].x + (corners[2].x - corners[3].x) * anchor.x,
            corners[3].y + (corners[2].y - corners[3].y) * anchor.x,
        };
        Point position{
            top.x + (bottom.x - top.x) * anchor.y,
            top.y + (bottom.y - top.y) * anchor.y,
        };
        if (portal.matchesTransform()) {
            // Derive the replay transform from the corners relative to the interpolated anchor position.
            std::array<Point, 4> relative;
            for (size_t index = 0; index < 4; ++index) {
                relative[index] = {corners[index].x - position.x, corners[index].y - position.y};
            }
            const Point size{source.bounds().size.width, source.bounds().size.height};
            placement.transform = cornerMatrix(relative, size, anchor);
            // Snap corner matrices within floating-point rounding of the identity back to exact identity
            // so translated sources do not trigger unnecessary projection passes (`TransformClass.h`).
            if (withinResidueOfIdentity(placement.transform)) {
                placement.transform = Transform3D{};
            }
        } else {
            placement.transform = Transform3D{};
        }
        if (portal.matchesPosition()) {
            // Out of the portal's own frame transform: the frame translation subtracted when the frame has no
            // matrix, its inverse applied otherwise.
            const ProjectionMatrix &frame = *scene.portalFrame;
            if (isTranslation(frame)) {
                position = {position.x - frame[6], position.y - frame[7]};
            } else {
                position = applyInverse(fusedInverse(frame), position);
            }
        } else {
            // Otherwise the copy sits at the portal layer's own anchor point, centred.
            const auto &bounds = portal.bounds();
            const Point ownAnchor = portal.anchorPoint();
            position = {bounds.size.width * ownAnchor.x, bounds.size.height * ownAnchor.y};
            placement.anchorPoint = {0.5, 0.5};
        }
        placement.position = position;
    }
    if (portal.matchesOpacity()) {
        // The source's opacity divided by the portal's ancestors' opacity, clamped to [0, 1];
        // non-finite ratios fall back to 0.
        const float ratio = scene.sourceOpacity / scene.parentsOpacity;
        const float opacity = std::isfinite(ratio) ? std::clamp(ratio, 0.0f, 1.0f) : 0.0f;
        const auto byte = static_cast<uint8_t>(opacity * 255.0f + 0.5f);
        placement.opacity = byte / 255.0;
    }
    return placement;
}

Transform3D replayGeometryTransform(const Layer &source, const ReplayPlacement &placement) {
    if (!source.flipsHorizontalAxis()) {
        return placement.transform;
    }
    return Layer::horizontallyFlippedTransform(
        placement.transform, source.bounds().size.width, placement.anchorPoint.x
    );
}

Point replayAnchor(const Layer &source, const ReplayPlacement &placement) {
    const auto &bounds = source.bounds();
    return {
        bounds.origin.x + bounds.size.width * placement.anchorPoint.x,
        bounds.origin.y + bounds.size.height * placement.anchorPoint.y
    };
}

Point replayLayoutOrigin(const Layer &source, const ReplayPlacement &placement) {
    const auto &bounds = source.bounds();
    return {
        placement.position.x - bounds.size.width * placement.anchorPoint.x - bounds.origin.x,
        placement.position.y - bounds.size.height * placement.anchorPoint.y - bounds.origin.y
    };
}

} // namespace ipr::rendering
