//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/ContextMapping.h"
#include "Rendering/ContinuousCorner.h"
#include "Rendering/Projection.h"
#include "Rendering/RasterGeometry.h"

#include "Rendering/ContentEncoding.h"
#include "Rendering/RectGeometry.h"
#include "Rendering/SDFField.h"
#include "Rendering/RenderState.h"
#include "Scene/ColorMatrix.h"
#include "Scene/SDFEffect.h"
#include "Scene/Layer.h"
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

namespace ipr::rendering {

/// An analytic clip carried with the content rather than rasterized into a mask.
struct RoundedClip {
    // Center relative to the entry's frame origin, in target points; remains valid when an entry
    // is translated.
    Point center;
    /// Half size and radii in the clipping layer's points.
    Size halfSize;
    CornerRadii radii;
    CornerCurve curve = CornerCurve::Continuous;
    std::array<Point, 4> blend;
    /// The clipping layer's points per target point on each axis: a point's offset from `center`
    /// times `scale` is in the clip's space, so a circular corner stays a circle in that space under
    /// a context mapping's scale.
    Size scale{1, 1};
    /// A corner mask's regions, in the clip's space about its center (a
    /// point's offset from `center` times `scale`), where the clip covers everything: the mask that
    /// copies and restores the destination applies the clip there once. Their edges lie on the
    /// target's pixel grid.
    std::array<Rect, 4> maskRegions{};
    uint8_t maskRegionCount = 0;
    /// The clip's outer rectangle transported through nested homogeneous mappings.
    /// Rounded contours additionally carry their inverse homogeneous local mapping.
    std::optional<std::array<HomogeneousPoint, 4>> projectedCorners;
    /// Destination points to the centered local contour, including its homogeneous denominator.
    std::optional<ProjectionMatrix> projectedToLocal;
    std::optional<std::array<double, 2>> projectedHorizontalBounds;
    /// Content-edge coverage only: unnamed edges are limited by rasterization at pixel centers.
    uint8_t edgeAntialiasingMask = EdgeAntialiasingAllEdges;
};

struct SDFEffectContent {
    SDFEffect effect;
    double offset = 0;
    bool normalizesDistance = false;
    Size inputPixelSize;
};

/// The placement and meaning of one rendered region, independent of its texture.
struct RenderContentGeometry {
    std::weak_ptr<Layer> layer;
    /// Where the region is drawn, in the current target's point space.
    Rect frame;
    std::optional<std::array<HomogeneousPoint, 4>> projectedCorners;
    /// Local edge identities retained while the draw support crosses nested mappings.
    uint8_t projectedEdgeAntialiasingMask = 0;
    std::vector<RoundedClip> roundedClips;
    double opacity = 0;
    /// The draw color's red, green and blue over its alpha, `opacity`: the region is drawn with the
    /// premultiplied color (tint × opacity, opacity). One for a plain
    /// opacity; a fold into the node color tints it.
    std::array<float, 3> tint{1, 1, 1};
    CompositingMode compositingMode = CompositingMode::SourceOver;
    /// The source rect mapped onto the frame, normalised to the texture (may be clip-cropped).
    Rect atlasRect;
    /// The initialised source region, normalised; sampling is clamped to its texel centres.
    Rect sampleRect;
    ContentEncoding encoding = colorEncoding();
    /// The premultiplied RGBA the region is filled with when it is one color and drawn without a
    /// texture; the texture rects are then unused.
    std::optional<std::array<double, 4>> solidColor;
    /// A field of one element evaluated where it is read, without a texture
    /// (`SDFField::inlinesElement`); the texture rects are then unused.
    std::optional<SDFInlineElement> sdfElement;
    std::shared_ptr<const SDFEffectContent> sdfEffect;
    /// A color matrix a backend applies to the region's covered color where it is composited.
    std::optional<ipr::ColorMatrix> colorMatrix;
    bool mipmapped = false;
    RenderState state = RenderState::Ready;
    Size sourceSurfaceSize;
};

/// The layer's bounds rounded with its corner radii and curve, with its center in target points
/// (relative to the target's origin), whether or not the layer clips to them; nothing when no corner
/// is rounded. A gradient layer's fill is drawn within it (`FrameBuilder::appendGradientContents`).
inline std::optional<RoundedClip> roundedBoundsClip(const Layer &layer, const ContextMapping &mapping) {
    if (!layer.hasRoundedCorners()) {
        return std::nullopt;
    }
    const auto bounds = standardized(layer.bounds());
    RoundedClip clip;
    clip.halfSize = {bounds.size.width * 0.5, bounds.size.height * 0.5};
    clip.radii = layer.cornerRadii();
    if (!clip.radii.hasRoundedCorners()) {
        return std::nullopt;
    }
    clip.center = {mapping.mapX(bounds.origin.x) + clip.halfSize.width * mapping.scaleX,
        mapping.mapY(bounds.origin.y) + clip.halfSize.height * mapping.scaleY};
    clip.scale = {1 / mapping.scaleX, 1 / mapping.scaleY};
    clip.curve = layer.cornerCurve();
    const auto radii = clip.radii.values();
    // Corners in `values()` order: top-left, bottom-left, bottom-right, top-right.
    constexpr size_t horizontalNeighbor[4] = {3, 2, 1, 0};
    constexpr size_t verticalNeighbor[4] = {1, 0, 3, 2};
    const auto sideFactor = [](double radius, double neighbor, double halfLength) {
        return continuousCornerCircularBlend(2.0 * halfLength, radius + neighbor);
    };
    for (size_t index = 0; index < radii.size(); ++index) {
        if (radii[index] > 0) {
            clip.blend[index] = {sideFactor(radii[index], radii[horizontalNeighbor[index]], clip.halfSize.width),
                sideFactor(radii[index], radii[verticalNeighbor[index]], clip.halfSize.height)};
        }
    }
    return clip;
}

/// The layer's bounds clip with its center in target points (relative to the target's origin),
/// or nothing when the layer clips no rounded corner. `appendRoundedClip` places it on an entry.
inline std::optional<RoundedClip> roundedClipOfLayer(const Layer &layer, const ContextMapping &mapping) {
    if (!layer.clipToBounds()) {
        return std::nullopt;
    }
    return roundedBoundsClip(layer, mapping);
}

/// Places `clip`, centered in target points, on `content` (whose clips are relative to its frame).
inline void appendRoundedClip(RenderContentGeometry &content, RoundedClip clip) {
    clip.center.x -= content.frame.origin.x;
    clip.center.y -= content.frame.origin.y;
    content.roundedClips.push_back(clip);
}

/// Append a bounds clip without an intermediate mask or a change to batching policy.
inline void appendRoundedClip(RenderContentGeometry &content, const Layer &layer, const ContextMapping &mapping) {
    if (content.encoding.kind != RenderContentKind::Color) {
        return;
    }
    if (const auto clip = roundedClipOfLayer(layer, mapping)) {
        appendRoundedClip(content, *clip);
    }
}

/// The square of a clip's corner, in the shader's corner order (top-left, bottom-left,
/// bottom-right, top-right), outside which the corner's curve and the clip's rectangle agree: the
/// radius along each edge, or `continuousBoxValue`'s expanded radius for a continuous curve, up to
/// the half size. In target points for a clip centered in target points; empty for a corner
/// without a radius.
inline Rect roundedClipCornerSquare(const RoundedClip &clip, size_t corner) {
    const double radius = std::max(clip.radii.values()[corner], 0.0);
    if (radius <= 0) {
        return {};
    }
    // `continuousBoxValue`'s expansion factor, rounded up (`CompositeVariant.cpp`).
    const double extent = radius * (clip.curve == CornerCurve::Continuous ? kContinuousCornerExpansionUpperBound : 1.0);
    const double width = std::min(extent, clip.halfSize.width) / clip.scale.width;
    const double height = std::min(extent, clip.halfSize.height) / clip.scale.height;
    const double left = clip.center.x - clip.halfSize.width / clip.scale.width;
    const double top = clip.center.y - clip.halfSize.height / clip.scale.height;
    const double right = clip.center.x + clip.halfSize.width / clip.scale.width;
    const double bottom = clip.center.y + clip.halfSize.height / clip.scale.height;
    const bool leftEdge = corner == 0 || corner == 1;
    const bool topEdge = corner == 0 || corner == 3;
    return {leftEdge ? left : right - width, topEdge ? top : bottom - height, width, height};
}

/// The clip, centered in target points, with a corner mask's `regions` (target points, at most
/// four), where it covers everything (`RoundedClip::maskRegions`).
inline RoundedClip withMaskRegions(RoundedClip clip, const std::vector<Rect> &regions) {
    for (const auto &region : regions) {
        if (clip.maskRegionCount == clip.maskRegions.size()) {
            break;
        }
        clip.maskRegions[clip.maskRegionCount++] = {(region.origin.x - clip.center.x) * clip.scale.width,
            (region.origin.y - clip.center.y) * clip.scale.height, region.size.width * clip.scale.width,
            region.size.height * clip.scale.height};
    }
    return clip;
}

inline RoundedClip rasterRoundedClipBounds(const RoundedClip &clip, double renderScale) {
    // Match the corner quads' top-left fill rule. A pixel center on the left or top edge
    // belongs to the clip, while one on the right or bottom edge lies outside it.
    const auto rasterEdge = [renderScale](double edge) {
        return std::ceil(static_cast<float>(edge * renderScale) - 0.5f) / renderScale;
    };
    const double left = rasterEdge(clip.center.x - clip.halfSize.width / clip.scale.width);
    const double right = rasterEdge(clip.center.x + clip.halfSize.width / clip.scale.width);
    const double top = rasterEdge(clip.center.y - clip.halfSize.height / clip.scale.height);
    const double bottom = rasterEdge(clip.center.y + clip.halfSize.height / clip.scale.height);
    RoundedClip result;
    result.center = {(left + right) * 0.5, (top + bottom) * 0.5};
    result.halfSize = {(right - left) * 0.5, (bottom - top) * 0.5};
    result.curve = CornerCurve::Circular;
    return result;
}

/// Whether two clips, each centered relative to its own frame origin, are the same shape.
inline bool
sameRoundedClip(const RoundedClip &first, Point firstOrigin, const RoundedClip &second, Point secondOrigin) {
    const auto close = [](double a, double b) {
        return std::abs(a - b) <= 1e-9 * std::max({1.0, std::abs(a), std::abs(b)});
    };
    const auto firstRadii = first.radii.values();
    const auto secondRadii = second.radii.values();
    for (size_t corner = 0; corner < firstRadii.size(); ++corner) {
        if (!close(firstRadii[corner], secondRadii[corner])) {
            return false;
        }
    }
    return first.curve == second.curve && first.maskRegionCount == 0 && second.maskRegionCount == 0 &&
        close(first.center.x + firstOrigin.x, second.center.x + secondOrigin.x) &&
        close(first.center.y + firstOrigin.y, second.center.y + secondOrigin.y) &&
        close(first.halfSize.width, second.halfSize.width) && close(first.halfSize.height, second.halfSize.height) &&
        close(first.scale.width, second.scale.width) && close(first.scale.height, second.scale.height);
}

inline void copyRoundedClips(const RenderContentGeometry &source, RenderContentGeometry &destination) {
    for (auto clip : source.roundedClips) {
        clip.center.x += source.frame.origin.x - destination.frame.origin.x;
        clip.center.y += source.frame.origin.y - destination.frame.origin.y;
        destination.roundedClips.push_back(clip);
    }
}

/// The state of a region holding `encoding`: an empty field stays a typed empty; anything else
/// is ready.
inline RenderState stateForEncoding(const ContentEncoding &encoding) {
    return encoding.kind == RenderContentKind::Field && encoding.empty ? RenderState::Empty : RenderState::Ready;
}

/// Crops the destination `frame` to `clip` and its `uv` rect by the same fractions. False when
/// nothing remains; an absent clip is unbounded.
inline bool cropRenderContent(Rect &frame, Rect &uv, const std::optional<Rect> &clip) {
    if (!clip) {
        return true;
    }
    const Rect original = standardized(frame);
    const auto cropped = intersection(original, *clip);
    if (!cropped) {
        return false;
    }
    if (*cropped == original) {
        frame = original;
        return true;
    }
    const double leftFraction = (cropped->origin.x - original.origin.x) / original.size.width;
    const double rightFraction = (original.origin.x + original.size.width - (cropped->origin.x + cropped->size.width)) / original.size.width;
    const double topFraction = (cropped->origin.y - original.origin.y) / original.size.height;
    const double bottomFraction = (original.origin.y + original.size.height - (cropped->origin.y + cropped->size.height)) / original.size.height;
    uv = {
        uv.origin.x + leftFraction * uv.size.width,
        uv.origin.y + topFraction * uv.size.height,
        uv.size.width * (1.0 - leftFraction - rightFraction),
        uv.size.height * (1.0 - topFraction - bottomFraction),
    };
    frame = *cropped;
    return true;
}

/// Extend named content edges to their touched pixels, preserving the linear texture mapping.
/// A rectangular analytic clip carries exact coverage; intersection with other clips must be
/// integrated once. Unnamed edges retain center-based pixel rounding. No surface is introduced.
inline bool prepareRenderContentEdges(
    RenderContentGeometry &content,
    uint8_t mask,
    double scale,
    const std::optional<Rect> &clip
) {
    mask &= EdgeAntialiasingAllEdges;
    if (!mask) {
        return cropRenderContent(content.frame, content.atlasRect, clip);
    }
    const auto exact = standardized(content.frame);
    if (!(scale > 0) || !std::isfinite(scale) || !sizeIsDrawable(exact.size)) {
        return false;
    }
    const double x0 = exact.origin.x;
    const double y0 = exact.origin.y;
    const double x1 = x0 + exact.size.width;
    const double y1 = y0 + exact.size.height;
    if (!std::isfinite(x0 * scale) || !std::isfinite(y0 * scale) ||
        !std::isfinite(x1 * scale) || !std::isfinite(y1 * scale)) {
        return false;
    }
    const auto edge = [scale, mask](double value, uint8_t bit, bool lower) {
        return (mask & bit) ? (lower ? std::floor(value * scale) : std::ceil(value * scale)) / scale : value;
    };
    const double left = edge(x0, EdgeAntialiasingMinXEdge, true);
    const double top = edge(y0, EdgeAntialiasingMinYEdge, true);
    const double right = edge(x1, EdgeAntialiasingMaxXEdge, false);
    const double bottom = edge(y1, EdgeAntialiasingMaxYEdge, false);
    auto &uv = content.atlasRect;
    const double u = uv.size.width / exact.size.width, v = uv.size.height / exact.size.height;
    uv = {uv.origin.x + (left - x0) * u, uv.origin.y + (top - y0) * v,
        (right - left) * u, (bottom - top) * v};
    content.frame = {left, top, right - left, bottom - top};
    if (!cropRenderContent(content.frame, content.atlasRect, clip)) {
        return false;
    }
    const auto boundary = [scale, mask](double value, uint8_t bit) {
        return (mask & bit) ? value : std::round(value * scale) / scale;
    };
    const double coveredLeft = boundary(x0, EdgeAntialiasingMinXEdge);
    const double coveredTop = boundary(y0, EdgeAntialiasingMinYEdge);
    const double coveredRight = boundary(x1, EdgeAntialiasingMaxXEdge);
    const double coveredBottom = boundary(y1, EdgeAntialiasingMaxYEdge);
    if (coveredRight <= coveredLeft || coveredBottom <= coveredTop) {
        return false;
    }
    RoundedClip coverage;
    coverage.center = {(coveredLeft + coveredRight) / 2 - content.frame.origin.x,
        (coveredTop + coveredBottom) / 2 - content.frame.origin.y};
    coverage.halfSize = {(coveredRight - coveredLeft) / 2, (coveredBottom - coveredTop) / 2};
    coverage.curve = CornerCurve::Circular;
    content.projectedEdgeAntialiasingMask = mask;
    coverage.edgeAntialiasingMask = mask;
    content.roundedClips.push_back(coverage);
    return true;
}

} // namespace ipr::rendering
