//
//  Created by ktiays on 2026/11/9.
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

namespace ipr::webgpu {

/// What a content rasterized on the GPU by the path field kernel hands the atlas update: its prepared
/// segments, in raster pixels, and its premultiplied fill and stroke colors.
struct PathFieldInput {
    std::shared_ptr<const path::PathSegmentCacheEntry> segments;
    std::array<float, 4> fillColor{0, 0, 0, 0};
    std::array<float, 4> strokeColor{0, 0, 0, 0};
};

/// The WebGPU execution of a content model (`ipr::LayerContent`), as `metal::ContentRasterizer` is
/// Metal's: it references its model without owning it, and the renderer caches one per model. Core's
/// atlas update rasterizes a content in one of two ways: on the
/// host, as premultiplied BGRA8 pixels the renderer stages and copies into the slot (images), or on the
/// GPU, as path segments the path field kernel rasterizes into the slot (shapes).
class ContentRasterizer {
public:
    virtual ~ContentRasterizer() = default;
    virtual LayerContent &model() const = 0;
    virtual Size preparedSize(double scale) { return model().contentSize(scale); }
    virtual Size preparedRasterSize(double scale) { return model().rasterSize(scale); }
    /// The content's straight color when it is one color over its bounds: Core draws it from the
    /// color, without a raster (`ContentBackend::prepareSolidFill`).
    virtual std::optional<Color> prepareSolidFill() { return std::nullopt; }
    virtual bool isImageContent() const { return model().isImageContent(); }
    virtual bool requiresHighPrecisionTexture() const { return model().requiresHighPrecisionTexture(); }
    RenderState preparationState() const { return model().preparationState(); }
    /// Whether the content can rasterize a region of its raster (`ContentBackend::rendersRegions`).
    virtual bool rendersRegions() const { return false; }
    /// Whether its last raster was opaque at every pixel (`ContentBackend::rendersOpaque`).
    virtual bool rendersOpaque() const { return false; }
    /// The content's raster on the host: `width` × `height` top-down, premultiplied BGRA8 pixels of
    /// the whole raster, or of `region` of it. False when the content has no host raster.
    virtual bool rasterizePixels(size_t width, size_t height, const std::optional<Rect> &region, std::vector<uint8_t> &pixels) {
        return false;
    }
    /// The content's raster as path segments at `renderScale`, for the path field kernel. False when
    /// the content is not a path, or its geometry failed (its preparation state is then `Failed`).
    virtual bool preparePathField(double renderScale, PathFieldInput &input) { return false; }
};

/// The rasterizer of `content` through the WebGPU content registry (Metal's `ContentRegistry`):
/// null for an output reference, which is a scheduled resource and never occupies an atlas slot.
std::shared_ptr<ContentRasterizer> rasterizerForContent(const std::shared_ptr<LayerContent> &content);

} // namespace ipr::webgpu
