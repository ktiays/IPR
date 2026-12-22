//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/LayerMask.h"
#include "Rendering/RectGeometry.h"
#include "Rendering/RenderContent.h"
#include <cmath>

namespace ipr::rendering {

std::array<double, 4> layerMaskTransform(const Rect &frame, const Rect &atlasRect, const Rect &maskFrame, const Rect &maskAtlasRect) {
    // A point x of the frame has the entry's coordinate u = a.x + (x − f.x) a.w / f.w and the mask's
    // u' = m.x + (x − mf.x) m.w / mf.w; eliminating x gives u' = u s + o per axis.
    const auto axis = [](double origin, double size, double atlasOrigin, double atlasSize, double maskOrigin, double maskSize,
                          double maskAtlasOrigin, double maskAtlasSize, double &scale, double &offset) {
        if (!(atlasSize != 0) || !(maskSize != 0)) {
            scale = 0;
            offset = maskAtlasOrigin;
            return;
        }
        const double pointsPerEntryUnit = size / atlasSize;
        const double maskUnitsPerPoint = maskAtlasSize / maskSize;
        scale = pointsPerEntryUnit * maskUnitsPerPoint;
        offset = maskAtlasOrigin + (origin - atlasOrigin * pointsPerEntryUnit - maskOrigin) * maskUnitsPerPoint;
    };
    const Rect f = standardized(frame);
    const Rect m = standardized(maskFrame);
    std::array<double, 4> transform{};
    axis(f.origin.x, f.size.width, atlasRect.origin.x, atlasRect.size.width, m.origin.x, m.size.width, maskAtlasRect.origin.x,
        maskAtlasRect.size.width, transform[0], transform[2]);
    axis(f.origin.y, f.size.height, atlasRect.origin.y, atlasRect.size.height, m.origin.y, m.size.height, maskAtlasRect.origin.y,
        maskAtlasRect.size.height, transform[1], transform[3]);
    return transform;
}

std::optional<std::array<double, 4>>
layerMaskPixelBounds(const std::optional<Rect> &extent, const Rect &coverage, double renderScale, bool inverts) {
    if (isNullRect(coverage) || !(renderScale > 0)) {
        return std::nullopt;
    }
    std::optional<Rect> region = coverage;
    if (!inverts) {
        if (!extent || isNullRect(*extent)) {
            return std::nullopt;
        }
        region = intersection(*extent, coverage);
    }
    if (!region) {
        return std::nullopt;
    }
    const double minX = std::floor(rectMinX(*region) * renderScale);
    const double minY = std::floor(rectMinY(*region) * renderScale);
    const double maxX = std::ceil(rectMaxX(*region) * renderScale);
    const double maxY = std::ceil(rectMaxY(*region) * renderScale);
    if (!(maxX > minX) || !(maxY > minY) || !std::isfinite(maxX - minX) || !std::isfinite(maxY - minY)) {
        return std::nullopt;
    }
    return std::array<double, 4>{minX, minY, maxX, maxY};
}

bool applyLayerMask(RenderContent &entry, const RenderContent *mask, bool inverts) {
    if (!mask || !mask->surface) {
        // An empty mask drops non-inverted content and passes inverted content through unchanged.
        return inverts;
    }
    if (!inverts && !cropRenderContent(entry.frame, entry.atlasRect, standardized(mask->frame))) {
        return false;
    }
    auto draw = std::make_shared<LayerMaskDraw>();
    draw->surface = mask->surface;
    draw->transform = layerMaskTransform(entry.frame, entry.atlasRect, mask->frame, mask->atlasRect);
    draw->sampleRect = mask->sampleRect;
    draw->inverts = inverts;
    draw->pooled = mask->pooled;
    entry.maskDraw = std::move(draw);
    return true;
}

} // namespace ipr::rendering
