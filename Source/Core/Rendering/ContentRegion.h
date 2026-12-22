//
//  Created by ktiays on 2026/9/25.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RasterGeometry.h"
#include "Rendering/RectGeometry.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace ipr::rendering {

/// Raster pixels a draw reads beyond the ones it shows: bilinear filtering at a shown pixel on
/// the region's edge reads the texel next to it.
inline constexpr double kContentRegionSamplingMargin = 2;

/// The pixel extent of a raster of `rasterSize` (fractional pixels): [0, ceil(size)].
inline Rect contentRasterExtent(Size rasterSize) {
    return {0, 0, std::ceil(std::max(0.0, rasterSize.width)), std::ceil(std::max(0.0, rasterSize.height))};
}

/// The pixels of a content raster of `rasterSize` that one draw reads, when the raster fills
/// `frame` (points in the draw's target) and the draw is clipped to `clip` (points; none when it
/// is not clipped). The part of the frame inside the clip, mapped to raster pixels, grown by the
/// sampling margin, snapped outward to whole pixels and clamped to the raster's pixel extent.
/// Without a clip it is the whole extent; nothing when the draw shows nothing.
inline std::optional<Rect> contentRegionForDraw(Rect frame, Size rasterSize, const std::optional<Rect> &clip) {
    const Rect extent = contentRasterExtent(rasterSize);
    if (!hasExtent(frame) || !hasExtent(extent) || !std::isfinite(rasterSize.width) || !std::isfinite(rasterSize.height)) {
        return std::nullopt;
    }
    if (!clip) {
        return extent;
    }
    frame = standardized(frame);
    const auto visible = intersection(frame, *clip);
    if (!visible) {
        return std::nullopt;
    }
    const double scaleX = rasterSize.width / frame.size.width;
    const double scaleY = rasterSize.height / frame.size.height;
    const double x0 = std::floor((visible->origin.x - frame.origin.x) * scaleX - kContentRegionSamplingMargin);
    const double y0 = std::floor((visible->origin.y - frame.origin.y) * scaleY - kContentRegionSamplingMargin);
    const double x1 = std::ceil((visible->origin.x + visible->size.width - frame.origin.x) * scaleX + kContentRegionSamplingMargin);
    const double y1 = std::ceil((visible->origin.y + visible->size.height - frame.origin.y) * scaleY + kContentRegionSamplingMargin);
    return intersection(Rect{x0, y0, x1 - x0, y1 - y0}, extent);
}

/// A windowed raster holds more than its draws need, so moving them re-renders it only once they
/// leave the window: the window grows the needed region by this many pixels on each side.
inline constexpr double kContentWindowMargin = 512;
/// Window edges lie on multiples of this many pixels, so nearby regions give the same window.
inline constexpr double kContentWindowGranularity = 256;

/// True when `window` holds every pixel of `region`.
inline bool windowCovers(const Rect &window, const Rect &region) {
    return window.origin.x <= region.origin.x && window.origin.y <= region.origin.y &&
        window.origin.x + window.size.width >= region.origin.x + region.size.width &&
        window.origin.y + window.size.height >= region.origin.y + region.size.height;
}

/// A window moves once the needed region comes this close to one of its edges that is not the
/// raster's own edge, so a move draws a band of this order while the window still covers the
/// region, rather than the whole window after the region has left it.
inline constexpr double kContentWindowRefreshDistance = 256;

/// True when `window` still serves `region` of a raster of `rasterSize`: it covers the region with
/// the refresh distance to spare on each side where it does not reach the raster's extent.
inline bool windowServes(const Rect &window, const Rect &region, Size rasterSize) {
    if (!windowCovers(window, region)) {
        return false;
    }
    const Rect extent = contentRasterExtent(rasterSize);
    const double windowMaxX = window.origin.x + window.size.width;
    const double windowMaxY = window.origin.y + window.size.height;
    const double regionMaxX = region.origin.x + region.size.width;
    const double regionMaxY = region.origin.y + region.size.height;
    return (window.origin.x <= 0 || region.origin.x - window.origin.x >= kContentWindowRefreshDistance) &&
        (window.origin.y <= 0 || region.origin.y - window.origin.y >= kContentWindowRefreshDistance) &&
        (windowMaxX >= extent.size.width || windowMaxX - regionMaxX >= kContentWindowRefreshDistance) &&
        (windowMaxY >= extent.size.height || windowMaxY - regionMaxY >= kContentWindowRefreshDistance);
}

/// The parts of `window` outside `kept`, a rect inside it that already holds its pixels: the rows
/// above and below `kept` across the whole window, then the columns beside it within its rows.
/// Empty when `kept` is the whole window.
inline std::vector<Rect> windowBands(const Rect &window, const Rect &kept) {
    std::vector<Rect> bands;
    const double windowMaxX = window.origin.x + window.size.width;
    const double windowMaxY = window.origin.y + window.size.height;
    const double keptMaxX = kept.origin.x + kept.size.width;
    const double keptMaxY = kept.origin.y + kept.size.height;
    if (kept.origin.y > window.origin.y) {
        bands.push_back({window.origin.x, window.origin.y, window.size.width, kept.origin.y - window.origin.y});
    }
    if (keptMaxY < windowMaxY) {
        bands.push_back({window.origin.x, keptMaxY, window.size.width, windowMaxY - keptMaxY});
    }
    if (kept.origin.x > window.origin.x) {
        bands.push_back({window.origin.x, kept.origin.y, kept.origin.x - window.origin.x, kept.size.height});
    }
    if (keptMaxX < windowMaxX) {
        bands.push_back({keptMaxX, kept.origin.y, windowMaxX - keptMaxX, kept.size.height});
    }
    return bands;
}

/// The window a raster of `rasterSize` holds for the needed `region`: the region grown by the
/// window margin, snapped outward to the granularity and clamped to the raster's pixel extent.
/// A side longer than `maxDimension` is cut to it around the region, which it then covers
/// whenever the region's own side fits.
inline Rect contentWindow(const Rect &region, Size rasterSize, double maxDimension) {
    const Rect extent = contentRasterExtent(rasterSize);
    const auto axis = [maxDimension](double minimum, double length, double limit, double *start, double *size) {
        double lower = std::max(0.0, std::floor((minimum - kContentWindowMargin) / kContentWindowGranularity) * kContentWindowGranularity);
        double upper = std::min(limit, std::ceil((minimum + length + kContentWindowMargin) / kContentWindowGranularity) * kContentWindowGranularity);
        if (upper - lower > maxDimension) {
            if (length >= maxDimension) {
                lower = minimum;
            } else {
                lower = std::floor(minimum - (maxDimension - length) / 2);
            }
            lower = std::clamp(lower, 0.0, std::max(0.0, limit - maxDimension));
            upper = std::min(limit, lower + maxDimension);
        }
        *start = lower;
        *size = upper - lower;
    };
    Rect window;
    axis(region.origin.x, region.size.width, extent.size.width, &window.origin.x, &window.size.width);
    axis(region.origin.y, region.size.height, extent.size.height, &window.origin.y, &window.size.height);
    return window;
}

/// How much of a raster's needed pixels a window holds (`windowedRasterRect`).
enum class RasterWindow : uint8_t {
    /// The content window (`contentWindow`): the needed pixels grown by its margin and snapped to
    /// its granularity, so a cached raster moved by a few pixels keeps its window.
    content,
    /// The needed pixels alone, for a backdrop's raster: it is captured and filtered again
    /// whenever it is drawn, so the content window's margin would only enlarge the request.
    exact,
};

/// The part of an offscreen group's whole raster `whole` (its bounding box's pixel rect) that
/// its output can show: the window (`kind`) of the pixels inside `clip` grown by `reach`
/// points, where the enclosing target shows the group and its filters read. The window keeps the
/// whole raster's grid and phase and records where it starts in `cropX` and `cropY`; a content
/// window of a group moved by whole pixels stays the same until the clip leaves it. With nothing
/// inside, one pixel next to the clip. Not valid when the window exceeds `maxDimension` on either
/// axis.
inline RasterRect windowedRasterRect(const RasterRect &whole, const Rect &clip, double reach, double renderScale, double maxDimension,
    RasterWindow kind = RasterWindow::content) {
    const bool finiteClip = std::isfinite(clip.origin.x) && std::isfinite(clip.origin.y) &&
        std::isfinite(clip.size.width) && std::isfinite(clip.size.height);
    if (!whole.valid || !finiteClip || !std::isfinite(reach) || !std::isfinite(renderScale) || !(renderScale > 0)) {
        return whole;
    }
    const Rect region = standardized(clip);
    const double margin = std::max(0.0, reach);
    const auto axis = [](double minimum, double maximum, double extent) {
        const double lower = std::clamp(minimum, 0.0, extent - 1);
        return std::pair<double, double>{lower, std::clamp(maximum, lower + 1, extent)};
    };
    const auto [x0, x1] = axis(std::floor((region.origin.x - margin) * renderScale) - whole.pixelMinX,
        std::ceil((region.origin.x + region.size.width + margin) * renderScale) - whole.pixelMinX, whole.pixelWidth);
    const auto [y0, y1] = axis(std::floor((region.origin.y - margin) * renderScale) - whole.pixelMinY,
        std::ceil((region.origin.y + region.size.height + margin) * renderScale) - whole.pixelMinY, whole.pixelHeight);
    const Rect needed{x0, y0, x1 - x0, y1 - y0};
    const Rect window = kind == RasterWindow::exact ? needed : contentWindow(needed, {whole.pixelWidth, whole.pixelHeight}, maxDimension);
    RasterRect result = whole;
    result.pixelMinX += window.origin.x;
    result.pixelMinY += window.origin.y;
    result.pixelWidth = window.size.width;
    result.pixelHeight = window.size.height;
    result.cropX = window.origin.x;
    result.cropY = window.origin.y;
    result.valid = result.pixelWidth >= 1 && result.pixelHeight >= 1 && result.pixelWidth <= maxDimension && result.pixelHeight <= maxDimension;
    return result;
}

} // namespace ipr::rendering
