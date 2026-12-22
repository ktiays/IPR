//
//  Created by ktiays on 2026/10/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/CornerMask/MaskCorners.h"
#include "Rendering/ContinuousCorner.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace ipr::rendering {

std::optional<MaskCorners> MaskCorners::begin(const MaskCornersInput &input) {
    const auto &transform = input.transform;
    if (transform.b != 0 || transform.c != 0 || transform.a == 0 || transform.d == 0 ||
        !std::isfinite(transform.a) || !std::isfinite(transform.d) || !std::isfinite(transform.tx) ||
        !std::isfinite(transform.ty)) {
        return std::nullopt;
    }
    const auto &bounds = input.bounds;
    if (!std::isfinite(bounds.origin.x) || !std::isfinite(bounds.origin.y) ||
        !std::isfinite(bounds.size.width) || !std::isfinite(bounds.size.height) || bounds.size.width < 0 ||
        bounds.size.height < 0) {
        return std::nullopt;
    }
    MaskCorners result;
    result.continuous = input.curve == CornerCurve::Continuous;
    result.clampsCoordinates = input.radii.has_value();
    double radius = input.radius;
    uint8_t enabled = input.enabledCorners & 15;
    if (input.radii) {
        radius = 0;
        enabled = 0;
        for (size_t corner = 0; corner < 4; ++corner) {
            const auto pair = (*input.radii)[corner];
            if (!std::isfinite(pair.width) || !std::isfinite(pair.height) || pair.width < 0 ||
                pair.height < 0) {
                return std::nullopt;
            }
            radius = std::max({radius, pair.width, pair.height});
            constexpr double threshold = 1e-3;
            if (pair.width > threshold && pair.height > threshold) {
                enabled |= 1 << corner;
            }
        }
    }
    if (!std::isfinite(radius) || radius < 0) {
        return std::nullopt;
    }
    if (enabled == 0 || radius == 0 || input.destinationClip.size.width <= 0 ||
        input.destinationClip.size.height <= 0) {
        return result;
    }
    const double expanded = radius * (result.continuous ? kContinuousCornerExpansion : 1.0);
    const double inverseRadius = 1.0 / expanded;
    const Size extent{
        std::min(expanded, (bounds.size.width + 1) * 0.5), std::min(expanded, (bounds.size.height + 1) * 0.5)
    };
    const CornerMaskPoint extentRatio{
        static_cast<float>(extent.width * inverseRadius), static_cast<float>(extent.height * inverseRadius)
    };
    result.blend = {
        static_cast<float>(continuousCornerCircularBlendForExpandedRadius(bounds.size.width, expanded)),
        static_cast<float>(continuousCornerCircularBlendForExpandedRadius(bounds.size.height, expanded))
    };
    const float width = static_cast<float>(extent.width * transform.a);
    const float height = static_cast<float>(extent.height * transform.d);
    result.base = {{{0, 0}, {width, 0}, {width, height}, {0, height}}};
    const CornerMaskPoint minimum{std::min(width, 0.0f), std::min(height, 0.0f)};
    const CornerMaskPoint maximum{std::max(width, 0.0f), std::max(height, 0.0f)};
    result.captureSize = {
        std::ceil(maximum.x) - std::floor(minimum.x), std::ceil(maximum.y) - std::floor(minimum.y)
    };
    result.atlasSize = {result.captureSize.width * 2 + 4, result.captureSize.height * 2 + 4};
    if (!std::isfinite(result.atlasSize.width) || !std::isfinite(result.atlasSize.height) ||
        result.atlasSize.width > std::numeric_limits<int32_t>::max() ||
        result.atlasSize.height > std::numeric_limits<int32_t>::max()) {
        return std::nullopt;
    }
    const auto &clip = input.destinationClip;
    const double localX0 = (clip.origin.x - transform.tx) / transform.a;
    const double localX1 = (clip.origin.x + clip.size.width - transform.tx) / transform.a;
    const double localY0 = (clip.origin.y - transform.ty) / transform.d;
    const double localY1 = (clip.origin.y + clip.size.height - transform.ty) / transform.d;
    const Rect localClip{
        std::min(localX0, localX1),
        std::min(localY0, localY1),
        std::abs(localX1 - localX0),
        std::abs(localY1 - localY0)
    };
    constexpr std::array<size_t, 4> innerVertex{2, 3, 1, 0};
    for (size_t corner = 0; corner < 4; ++corner) {
        auto &entry = result.corners[corner];
        const bool left = (corner & 1) == 0;
        const bool top = corner < 2;
        const float x =
            static_cast<float>(left ? bounds.origin.x : (bounds.origin.x - extent.width) + bounds.size.width);
        const float y = static_cast<float>(
            top ? bounds.origin.y : (bounds.origin.y - extent.height) + bounds.size.height
        );
        entry.origin = {
            static_cast<float>(transform.a * x + transform.tx),
            static_cast<float>(transform.d * y + transform.ty)
        };
        entry.capture = {
            std::floor(static_cast<float>(minimum.x + entry.origin.x)),
            std::floor(static_cast<float>(minimum.y + entry.origin.y)),
            result.captureSize.width,
            result.captureSize.height
        };
        entry.atlasOrigin = {
            left ? 0 : result.captureSize.width + 2, top ? 0 : result.captureSize.height + 2
        };
        if ((enabled & (1 << corner)) == 0 ||
            std::min(entry.capture.origin.x + entry.capture.size.width, clip.origin.x + clip.size.width) <=
                std::max(entry.capture.origin.x, clip.origin.x) ||
            std::min(entry.capture.origin.y + entry.capture.size.height, clip.origin.y + clip.size.height) <=
                std::max(entry.capture.origin.y, clip.origin.y)) {
            continue;
        }
        const Point square{
            static_cast<float>(left ? bounds.origin.x : (bounds.origin.x - expanded) + bounds.size.width),
            static_cast<float>(top ? bounds.origin.y : (bounds.origin.y - expanded) + bounds.size.height)
        };
        Point intersectionOrigin{
            std::max(localClip.origin.x, square.x), std::max(localClip.origin.y, square.y)
        };
        Size intersectionSize{
            std::min(localClip.origin.x + localClip.size.width, square.x + expanded) - intersectionOrigin.x,
            std::min(localClip.origin.y + localClip.size.height, square.y + expanded) - intersectionOrigin.y
        };
        if (intersectionSize.width <= 0 || intersectionSize.height <= 0) {
            intersectionOrigin = localClip.origin;
            intersectionSize = {};
        }
        const Point center{square.x + (left ? expanded : 0), square.y + (top ? expanded : 0)};
        const std::array<Point, 4> intersection{
            {intersectionOrigin,
             {intersectionOrigin.x + intersectionSize.width, intersectionOrigin.y},
             {intersectionOrigin.x + intersectionSize.width, intersectionOrigin.y + intersectionSize.height},
             {intersectionOrigin.x, intersectionOrigin.y + intersectionSize.height}}
        };
        const double safeInnerRadius = std::max(0.0, expanded - 1.0);
        const double safeInnerRadiusSq = safeInnerRadius * safeInnerRadius;
        bool interior = safeInnerRadius > 0.0;
        for (const auto point : intersection) {
            const double dx = point.x - center.x;
            const double dy = point.y - center.y;
            interior = interior && dx * dx + dy * dy < safeInnerRadiusSq;
        }
        if (interior) {
            continue;
        }
        entry.skipped = false;
        float ratioX = extentRatio.x;
        float ratioY = extentRatio.y;
        if (input.radii) {
            ratioX *= static_cast<float>(radius / (*input.radii)[corner].width);
            ratioY *= static_cast<float>(radius / (*input.radii)[corner].height);
        }
        const float farX = -1.0f + ratioX;
        const float farY = -1.0f + ratioY;
        const float u0 = left ? -1.0f : farX;
        const float u1 = left ? farX : -1.0f;
        const float v0 = top ? -1.0f : farY;
        const float v1 = top ? farY : -1.0f;
        entry.circleTexcoords = {{{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}}};
        for (size_t vertex = 0; vertex < 4; ++vertex) {
            entry.vertices[vertex] = {
                result.base[vertex].x + entry.origin.x, result.base[vertex].y + entry.origin.y
            };
        }
        entry.innerVertex = innerVertex[corner];
    }
    return result;
}

std::optional<MaskCornersInput> maskCornersInputOfLayer(const Layer &layer, const ContextMapping &mapping) {
    const auto &radii = layer.cornerRadii();
    if (!layer.clipToBounds() || !radii.hasRoundedCorners() || !radii.isValid()) {
        return std::nullopt;
    }
    MaskCornersInput input;
    input.bounds = layer.bounds();
    input.transform = {mapping.scaleX, 0, 0, mapping.scaleY, mapping.mapX(0), mapping.mapY(0)};
    constexpr double unbounded = 1e30;
    input.destinationClip = {-unbounded, -unbounded, 2 * unbounded, 2 * unbounded};
    input.curve = layer.cornerCurve();
    const double uniform = radii.uniformRadius();
    if (layer.hasExplicitCornerRadii() || std::isnan(uniform)) {
        // Corner order: (minX, minY), (maxX, minY), (minX, maxY), (maxX, maxY).
        input.radii = std::array<Size, 4>{
            {{radii.topLeft, radii.topLeft},
             {radii.topRight, radii.topRight},
             {radii.bottomLeft, radii.bottomLeft},
             {radii.bottomRight, radii.bottomRight}}
        };
    } else {
        input.radius = static_cast<float>(uniform);
    }
    return input;
}

MaskCornersInput maskCornersInputInPixels(
    MaskCornersInput input,
    Point translation,
    double renderScale,
    Point surfaceOrigin,
    Rect clip
) {
    auto &transform = input.transform;
    transform.a *= renderScale;
    transform.d *= renderScale;
    transform.tx = (transform.tx + translation.x) * renderScale - surfaceOrigin.x;
    transform.ty = (transform.ty + translation.y) * renderScale - surfaceOrigin.y;
    input.destinationClip = clip;
    return input;
}

bool MaskCorners::empty() const {
    return std::all_of(corners.begin(), corners.end(), [](const auto &corner) { return corner.skipped; });
}

} // namespace ipr::rendering
