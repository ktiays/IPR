//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Path/PathSegmentCache.h"
#include "Scene/LayerContent.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ipr::webgl {

/// Prepared path segments in raster pixels and premultiplied fill/stroke colors for `PathFieldRasterizer`.
struct PathFieldInput {
    std::shared_ptr<const path::PathSegmentCacheEntry> segments;
    std::array<float, 4> fillColor{0, 0, 0, 0};
    std::array<float, 4> strokeColor{0, 0, 0, 0};
};

/// The WebGL execution of a content model (`ipr::LayerContent`), as `metal::ContentRasterizer` is Metal's:
/// it references its model without owning it, and the renderer caches one per model.
class ContentRasterizer {
public:
    virtual ~ContentRasterizer() = default;
    virtual LayerContent &model() const = 0;

    virtual Size preparedSize(double scale) {
        return model().contentSize(scale);
    }

    virtual Size preparedRasterSize(double scale) {
        return model().rasterSize(scale);
    }

    /// The content's straight color when it is uniform over its bounds (`ContentBackend::prepareSolidFill`).
    virtual std::optional<Color> prepareSolidFill() {
        return std::nullopt;
    }

    virtual bool isImageContent() const {
        return model().isImageContent();
    }

    virtual bool requiresHighPrecisionTexture() const {
        return model().requiresHighPrecisionTexture();
    }

    RenderState preparationState() const {
        return model().preparationState();
    }

    /// Whether the content can rasterize a region of its raster (`ContentBackend::rendersRegions`).
    virtual bool rendersRegions() const {
        return false;
    }

    /// Whether its last raster was opaque at every pixel (`ContentBackend::rendersOpaque`).
    virtual bool rendersOpaque() const {
        return false;
    }

    /// Premultiplied top-down BGRA8 pixels of the whole raster or of `region`.
    virtual bool rasterizePixels(
        size_t width,
        size_t height,
        const std::optional<Rect> &region,
        std::vector<uint8_t> &pixels
    ) {
        (void)width;
        (void)height;
        (void)region;
        (void)pixels;
        return false;
    }

    /// Path segments at `renderScale` for `PathFieldRasterizer`.
    virtual bool preparePathField(double renderScale, PathFieldInput &input) {
        (void)renderScale;
        (void)input;
        return false;
    }
};

/// The rasterizer of `content` through the WebGL content registry; null for `LayerOutputContent`.
std::shared_ptr<ContentRasterizer> rasterizerForContent(const std::shared_ptr<LayerContent> &content);

} // namespace ipr::webgl
