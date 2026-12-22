//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/RenderContext.h"
#include "Rendering/LayerGeometry.h"
#include "Rendering/RasterGeometry.h"
#include "Rendering/RectGeometry.h"
#include "Rendering/RenderContentGeometry.h"
#include <cmath>

namespace ipr {

void RenderContext::clipToLayer(const Layer &layer, bool rasterizesRoundedBounds) {
    if (defersInputClip(layer)) {
        return;
    }
    if (rasterizesRoundedBounds) {
        if (const auto rounded = rendering::roundedClipOfLayer(layer, mapping)) {
            const auto rasterClip = rendering::rasterRoundedClipBounds(*rounded, renderScale);
            const Rect bounds{
                rasterClip.center.x - rasterClip.halfSize.width,
                rasterClip.center.y - rasterClip.halfSize.height,
                rasterClip.halfSize.width * 2,
                rasterClip.halfSize.height * 2
            };
            clipRect = clipRect ? rendering::intersection(bounds, *clipRect) : std::optional<Rect>{bounds};
            if (!clipRect) {
                clipRect = Rect{};
            }
            return;
        }
    }
    clipRect = rendering::layerClipBounds(layer, mapping, clipRect);
}

bool RenderContext::defersInputClip(const Layer &layer) const {
    const auto owner = deferredInputClip_.lock();
    return owner && owner.get() == &layer;
}

std::optional<Rect> RenderContext::backdropBounds(Rect sourceBounds) const {
    std::optional<Rect> bounds = sourceBounds;
    if (clipRect) {
        bounds = rendering::intersection(*bounds, *clipRect);
        if (!bounds) {
            return std::nullopt;
        }
    }
    if (deferredInputBounds_) {
        bounds = rendering::intersection(*bounds, *deferredInputBounds_);
    }
    return bounds;
}

bool RenderContext::defersRoundedClip(const Layer &layer) const {
    const auto owner = deferredBoundsClip.lock();
    return owner && owner->backgroundLayer().get() == &layer && layer.filters().empty() &&
           layer.cornerRadii() == owner->cornerRadii() && layer.cornerCurve() == owner->cornerCurve() &&
           layer.bounds().origin == Point{} && layer.bounds().size == owner->bounds().size &&
           layer.layoutOrigin() == owner->bounds().origin && layer.transform() == Transform3D{};
}

void RenderContext::configureOffscreen(const Layer &layer, const rendering::RasterRect &raster) {
    deferredBoundsClip.reset();
    deferredInputClip_.reset();
    deferredInputBounds_.reset();
    targetMapping =
        targetMapping.translated({raster.pixelMinX / renderScale, raster.pixelMinY / renderScale});
    mapping.offset = {
        mapping.offset.x - raster.pixelMinX / renderScale, mapping.offset.y - raster.pixelMinY / renderScale
    };
    targetSize = {raster.pixelWidth / renderScale, raster.pixelHeight / renderScale};
    drawablePixelSize = {raster.pixelWidth, raster.pixelHeight};
    opacity = 1;
    tint = {1, 1, 1};
    // Offscreen isolation replaces the enclosing clip with the layer's local clip.
    clipRect = rendering::layerClipBounds(layer, mapping);
    targetBounds = Rect{0, 0, targetSize.width, targetSize.height};
}

std::optional<Rect> RenderContext::visibleBounds() const {
    if (!targetBounds) {
        return clipRect;
    }
    if (!clipRect) {
        return targetBounds;
    }
    const auto visible = rendering::intersection(*clipRect, *targetBounds);
    return visible ? *visible : Rect{clipRect->origin.x, clipRect->origin.y, 0, 0};
}

std::array<int32_t, 2> RenderContext::targetPixelGridAnchor() const {
    const double x = targetMapping.isTranslation() ? targetMapping.mapX(filterOrigin.x) : targetMapping.origin.x + filterOrigin.x;
    const double y = targetMapping.isTranslation() ? targetMapping.mapY(filterOrigin.y) : targetMapping.origin.y + filterOrigin.y;
    return {(int32_t)std::round(x * renderScale), (int32_t)std::round(y * renderScale)};
}

} // namespace ipr
