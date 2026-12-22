//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Layer.h"
#include <cmath>

namespace ipr::rendering {

/// True upward rounding of a pixel extent computed in double. No epsilon.
inline double pixelCeil(double value) {
    return std::ceil(value);
}

struct RasterRect {
    double pixelMinX;
    double pixelMinY;
    double pixelWidth;
    double pixelHeight;
    bool valid;
    /// Where the unrounded minimum edge lies within the first pixel, in [0, 1): content is drawn
    /// at this offset, so two rasters of equal phase and extent hold the same pixels wherever
    /// they are placed.
    double phaseX = 0;
    double phaseY = 0;
    /// Pixels between the start of the whole pixel rect and this raster's start, for a raster that
    /// holds a window of it (`windowedRasterRect`); zero for the whole rect.
    double cropX = 0;
    double cropY = 0;
};

/// Round target-space edges outward to the pixel grid. The caller supplies standardized edges
/// and the backend's dimension limit. Preserve the arithmetic order: rounding the extent alone
/// or adding an epsilon changes subpixel alignment and can drop an edge pixel.
inline RasterRect rasterRectForEdges(
    double minX,
    double minY,
    double maxX,
    double maxY,
    double renderScale,
    double maxDimension
) {
    RasterRect result;
    result.pixelMinX = std::floor(minX * renderScale);
    result.pixelMinY = std::floor(minY * renderScale);
    result.pixelWidth = std::ceil(maxX * renderScale) - result.pixelMinX;
    result.pixelHeight = std::ceil(maxY * renderScale) - result.pixelMinY;
    result.valid = result.pixelWidth >= 1 && result.pixelHeight >= 1 &&
        result.pixelWidth <= maxDimension && result.pixelHeight <= maxDimension;
    result.phaseX = minX * renderScale - result.pixelMinX;
    result.phaseY = minY * renderScale - result.pixelMinY;
    return result;
}

/// The pixel rect of `rect` (any orientation) rounded outward; see `rasterRectForEdges`.
inline RasterRect rasterRectForRect(const Rect &rect, double renderScale, double maxDimension) {
    const double x0 = std::fmin(rect.origin.x, rect.origin.x + rect.size.width);
    const double x1 = std::fmax(rect.origin.x, rect.origin.x + rect.size.width);
    const double y0 = std::fmin(rect.origin.y, rect.origin.y + rect.size.height);
    const double y1 = std::fmax(rect.origin.y, rect.origin.y + rect.size.height);
    return rasterRectForEdges(x0, y0, x1, y1, renderScale, maxDimension);
}

/// The raster rect in the enclosing space's points.
inline Rect pointRect(const RasterRect &raster, double renderScale) {
    return {raster.pixelMinX / renderScale, raster.pixelMinY / renderScale, raster.pixelWidth / renderScale, raster.pixelHeight / renderScale};
}

/// Whether an extent can be rastered: finite and positive on both axes.
inline bool sizeIsDrawable(Size size) {
    return size.width > 0 && size.height > 0 && std::isfinite(size.width) && std::isfinite(size.height);
}

/// A frame's edges in clip space (x and y in [-1, 1], y up), against the target's pixel extent.
struct ClipSpaceRect {
    double left;
    double top;
    double right;
    double bottom;
};

inline ClipSpaceRect clipSpaceRect(const Rect &frame, double renderScale, Size targetPixelSize) {
    const double left = frame.origin.x * renderScale;
    const double right = (frame.origin.x + frame.size.width) * renderScale;
    const double top = frame.origin.y * renderScale;
    const double bottom = (frame.origin.y + frame.size.height) * renderScale;
    return {
        left / targetPixelSize.width * 2.0 - 1.0,
        1.0 - top / targetPixelSize.height * 2.0,
        right / targetPixelSize.width * 2.0 - 1.0,
        1.0 - bottom / targetPixelSize.height * 2.0,
    };
}

} // namespace ipr::rendering
