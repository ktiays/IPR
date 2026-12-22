//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/CompositeVariant.h"
#include "Rendering/ContinuousCorner.h"
#include <algorithm>
#include <cmath>

namespace ipr::rendering {

namespace {

/// `continuousBoxValue`'s expanded radius factor (SDFMath.h), rounded up.
constexpr double kContinuousExpansion = kContinuousCornerExpansionUpperBound;
/// A split pays for its extra instances only with an interior this large, in target pixels and
/// as a fraction of the quad.
constexpr double kMinSplitInteriorPixels = 64 * 64;
constexpr double kMinSplitInteriorFraction = 0.25;

/// The clip's edges and the curved extent of each corner along both of its edges, in the shader's
/// corner order: top-left, bottom-left, bottom-right, top-right.
struct ClipExtents {
    double minX;
    double minY;
    double maxX;
    double maxY;
    std::array<double, 4> corners;
};

ClipExtents clipExtents(const RoundedClip &clip) {
    // A continuous clip evaluates `continuousBoxValue` or, for some corners, `sdgBox` with the
    // plain radius; the expanded radius bounds both.
    const double factor = clip.curve == CornerCurve::Continuous ? kContinuousExpansion : 1.0;
    const auto extent = [factor](double radius) {
        return std::max(radius, 0.0) * factor;
    };
    ClipExtents extents{
        clip.center.x - clip.halfSize.width,
        clip.center.y - clip.halfSize.height,
        clip.center.x + clip.halfSize.width,
        clip.center.y + clip.halfSize.height,
        {extent(clip.radii.topLeft), extent(clip.radii.bottomLeft), extent(clip.radii.bottomRight),
            extent(clip.radii.topRight)},
    };
    // A corner mask's region (`RoundedClip::maskRegions`) does not take the clip's own coverage:
    // each corner whose quadrant it reaches extends to its far side along both edges.
    for (size_t index = 0; index < clip.maskRegionCount; ++index) {
        const auto &region = clip.maskRegions[index];
        const double minX = clip.center.x + region.origin.x;
        const double minY = clip.center.y + region.origin.y;
        const double maxX = minX + region.size.width;
        const double maxY = minY + region.size.height;
        for (size_t corner = 0; corner < 4; ++corner) {
            const bool left = corner == 0 || corner == 1;
            const bool top = corner == 0 || corner == 3;
            if ((left ? minX >= clip.center.x : maxX <= clip.center.x) || (top ? minY >= clip.center.y : maxY <= clip.center.y)) {
                continue;
            }
            const double alongX = left ? maxX - extents.minX : extents.maxX - minX;
            const double alongY = top ? maxY - extents.minY : extents.maxY - minY;
            extents.corners[corner] = std::max(extents.corners[corner], std::max(alongX, alongY));
        }
    }
    return extents;
}

bool admissible(const RoundedClip &clip, double scale) {
    return std::isfinite(scale) && scale > 0 && std::isfinite(clip.center.x) && std::isfinite(clip.center.y) &&
        std::isfinite(clip.halfSize.width) && std::isfinite(clip.halfSize.height) && clip.halfSize.width > 0 &&
        clip.halfSize.height > 0 && std::isfinite(clip.scale.width) && std::isfinite(clip.scale.height) &&
        clip.scale.width > 0 && clip.scale.height > 0;
}

/// Whether the clip is evaluated in the entry's local units (`RoundedClip::scale` is 1).
bool unscaled(const RoundedClip &clip) {
    return clip.scale.width == 1 && clip.scale.height == 1;
}

/// The clip with its space taken as the local space: the proof then runs on regions mapped by
/// `toClipSpace`, with one pixel the longer of its two axis lengths in clip units.
RoundedClip inClipSpace(RoundedClip clip) {
    // Mask regions are already in the clip's space about its center.
    clip.scale = {1, 1};
    return clip;
}

/// Target pixels per clip unit on the axis where a pixel is longest in clip units.
double clipSpaceScale(const RoundedClip &clip, double scale) {
    return scale / std::max(clip.scale.width, clip.scale.height);
}

/// A local rect in the clip's space, about the clip's center, as the shader maps a point.
Rect toClipSpace(const RoundedClip &clip, const Rect &rect) {
    return {clip.center.x + (rect.origin.x - clip.center.x) * clip.scale.width,
        clip.center.y + (rect.origin.y - clip.center.y) * clip.scale.height, rect.size.width * clip.scale.width,
        rect.size.height * clip.scale.height};
}

Rect fromClipSpace(const RoundedClip &clip, const Rect &rect) {
    return {clip.center.x + (rect.origin.x - clip.center.x) / clip.scale.width,
        clip.center.y + (rect.origin.y - clip.center.y) / clip.scale.height, rect.size.width / clip.scale.width,
        rect.size.height / clip.scale.height};
}

/// One pixel in local units: the offset of a derivative quad's neighbor.
double pixelLength(double scale) {
    return 1.0 / scale;
}

/// The float32 evaluation error the proof allows for, in local units: of the fragment's local
/// position and of the clip value's subtractions.
double evaluationMargin(const RoundedClip &clip, double scale) {
    const double magnitude = std::abs(clip.center.x) + std::abs(clip.center.y) + clip.halfSize.width + clip.halfSize.height;
    return 1e-3 * pixelLength(scale) + 1e-5 * magnitude;
}

/// The distance inside the straight edges the proof needs: `value <= -(1 / sx + 1 / sy)`.
double edgeInset(const RoundedClip &clip, double scale) {
    return 2.0 * pixelLength(scale) + evaluationMargin(clip, scale);
}

uint32_t allClipsMask(size_t count) {
    const size_t omittable = std::min(count, kMaxOmittableClips);
    return omittable == 32 ? UINT32_MAX : (uint32_t{1} << omittable) - 1;
}

} // namespace

const char *compositeVariantName(CompositeVariant variant) {
    switch (variant) {
        case CompositeVariant::Plain:
            return "plain";
        case CompositeVariant::EdgeAntialiased:
            return "edgeAntialiased";
        case CompositeVariant::CircularClip:
            return "circularClip";
        case CompositeVariant::ContinuousClip:
            return "continuousClip";
        case CompositeVariant::General:
            return "general";
    }
    return "general";
}

bool clipIsOpaqueOver(const RoundedClip &clip, const Rect &region, double scale) {
    if (!admissible(clip, scale)) {
        return false;
    }
    if (!unscaled(clip)) {
        return clipIsOpaqueOver(inClipSpace(clip), toClipSpace(clip, standardized(region)), clipSpaceScale(clip, scale));
    }
    const Rect bounds = standardized(region);
    const double x0 = bounds.origin.x;
    const double y0 = bounds.origin.y;
    const double x1 = bounds.origin.x + bounds.size.width;
    const double y1 = bounds.origin.y + bounds.size.height;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) {
        return false;
    }
    const auto clipBounds = clipExtents(clip);
    const double inset = edgeInset(clip, scale);
    if (x0 < clipBounds.minX + inset || x1 > clipBounds.maxX - inset || y0 < clipBounds.minY + inset ||
        y1 > clipBounds.maxY - inset) {
        return false;
    }
    const double growth = pixelLength(scale) + evaluationMargin(clip, scale);
    const double gx0 = x0 - growth;
    const double gy0 = y0 - growth;
    const double gx1 = x1 + growth;
    const double gy1 = y1 + growth;
    for (size_t index = 0; index < clip.maskRegionCount; ++index) {
        const auto &region = clip.maskRegions[index];
        const double minX = clip.center.x + region.origin.x;
        const double minY = clip.center.y + region.origin.y;
        if (gx0 < minX + region.size.width && gx1 > minX && gy0 < minY + region.size.height && gy1 > minY) {
            return false;
        }
    }
    const auto &corners = clipBounds.corners;
    const bool avoidsTopLeft = gx0 >= clipBounds.minX + corners[0] || gy0 >= clipBounds.minY + corners[0];
    const bool avoidsBottomLeft = gx0 >= clipBounds.minX + corners[1] || gy1 <= clipBounds.maxY - corners[1];
    const bool avoidsBottomRight = gx1 <= clipBounds.maxX - corners[2] || gy1 <= clipBounds.maxY - corners[2];
    const bool avoidsTopRight = gx1 <= clipBounds.maxX - corners[3] || gy0 >= clipBounds.minY + corners[3];
    return avoidsTopLeft && avoidsBottomLeft && avoidsBottomRight && avoidsTopRight;
}

std::optional<Rect> clipOpaqueInterior(const RoundedClip &clip, double scale) {
    if (!admissible(clip, scale)) {
        return std::nullopt;
    }
    if (!unscaled(clip)) {
        const auto interior = clipOpaqueInterior(inClipSpace(clip), clipSpaceScale(clip, scale));
        return interior ? std::optional<Rect>(fromClipSpace(clip, *interior)) : std::nullopt;
    }
    const auto clipBounds = clipExtents(clip);
    const auto &corners = clipBounds.corners;
    const double inset = edgeInset(clip, scale);
    const double growth = pixelLength(scale) + evaluationMargin(clip, scale);
    // Slack for the rounding of piece edges normalized to the quad and mapped back.
    const double slack = 1e-6 * pixelLength(scale);
    const auto limit = [&](double cornerA, double cornerB) {
        return std::max(inset, std::max(cornerA, cornerB) + growth) + slack;
    };
    const double x0 = clipBounds.minX + limit(corners[0], corners[1]);
    const double x1 = clipBounds.maxX - limit(corners[2], corners[3]);
    const double y0 = clipBounds.minY + limit(corners[0], corners[3]);
    const double y1 = clipBounds.maxY - limit(corners[1], corners[2]);
    if (!(x1 > x0) || !(y1 > y0)) {
        return std::nullopt;
    }
    return Rect{x0, y0, x1 - x0, y1 - y0};
}

CompositeVariant compositeVariant(const std::vector<RoundedClip> &allClips, uint32_t clips, bool edgeAntialiased) {
    size_t evaluated = 0;
    const RoundedClip *single = nullptr;
    for (size_t index = 0; index < allClips.size(); ++index) {
        if (index >= kMaxOmittableClips || (clips & (uint32_t{1} << index))) {
            evaluated += 1;
            single = &allClips[index];
        }
    }
    if (evaluated == 0) {
        return edgeAntialiased ? CompositeVariant::EdgeAntialiased : CompositeVariant::Plain;
    }
    if (evaluated == 1 && !edgeAntialiased) {
        return single->curve == CornerCurve::Circular ? CompositeVariant::CircularClip : CompositeVariant::ContinuousClip;
    }
    return CompositeVariant::General;
}

void appendCompositeInstances(const CompositeCoverage &coverage, bool enabled, std::vector<CompositeInstance> &instances) {
    static const std::vector<RoundedClip> noClips;
    const auto &clips = coverage.clips ? *coverage.clips : noClips;
    const double width = coverage.localSize.width;
    const double height = coverage.localSize.height;
    const double scale = coverage.scale;
    const bool drawable = std::isfinite(width) && std::isfinite(height) && width > 0 && height > 0 &&
        std::isfinite(scale) && scale > 0;
    if (!enabled || !drawable) {
        instances.push_back({{0, 0, 1, 1}, allClipsMask(clips.size()), CompositeVariant::General});
        return;
    }

    const auto neededClips = [&](const Rect &region, uint32_t candidates) {
        uint32_t needed = 0;
        for (size_t index = 0; index < std::min(clips.size(), kMaxOmittableClips); ++index) {
            const uint32_t bit = uint32_t{1} << index;
            if ((candidates & bit) && !clipIsOpaqueOver(clips[index], region, scale)) {
                needed |= bit;
            }
        }
        return needed;
    };
    const Rect whole{0, 0, width, height};
    const uint32_t clipMask = neededClips(whole, allClipsMask(clips.size()));
    const bool alwaysEvaluated = clips.size() > kMaxOmittableClips;
    const auto append = [&](std::array<double, 4> piece, uint32_t mask) {
        instances.push_back({piece, mask, compositeVariant(clips, mask, coverage.edgeAntialiased)});
    };
    if (clipMask == 0 || alwaysEvaluated) {
        append({0, 0, 1, 1}, clipMask);
        return;
    }

    // The interior every remaining clip leaves opaque.
    std::optional<Rect> interior = whole;
    for (size_t index = 0; index < std::min(clips.size(), kMaxOmittableClips) && interior; ++index) {
        if (clipMask & (uint32_t{1} << index)) {
            const auto clipInterior = clipOpaqueInterior(clips[index], scale);
            interior = clipInterior ? intersection(*interior, *clipInterior) : std::nullopt;
        }
    }
    const double interiorPixels = interior ? interior->size.width * interior->size.height * scale * scale : 0;
    if (!interior || interiorPixels < kMinSplitInteriorPixels ||
        interiorPixels < kMinSplitInteriorFraction * width * height * scale * scale) {
        append({0, 0, 1, 1}, clipMask);
        return;
    }

    // Every piece edge is one of these four values per axis, so pieces that meet share it exactly.
    const double left = interior->origin.x / width;
    const double right = (interior->origin.x + interior->size.width) / width;
    const double top = interior->origin.y / height;
    const double bottom = (interior->origin.y + interior->size.height) / height;
    const auto localRect = [&](const std::array<double, 4> &piece) {
        return Rect{piece[0] * width, piece[1] * height, (piece[2] - piece[0]) * width, (piece[3] - piece[1]) * height};
    };
    const std::array<std::array<double, 4>, 5> pieces = {{
        {0, 0, 1, top},
        {0, top, left, bottom},
        {left, top, right, bottom},
        {right, top, 1, bottom},
        {0, bottom, 1, 1},
    }};
    for (const auto &piece : pieces) {
        if (!(piece[2] > piece[0]) || !(piece[3] > piece[1])) {
            continue;
        }
        append(piece, neededClips(localRect(piece), clipMask));
    }
}

} // namespace ipr::rendering
