//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Path/PathSegmentCache.h"
#include "Rendering/FrameMetrics.h"
#include "Rendering/SurfaceRegistry.h"
#include "Scene/LayerContent.h"
#include "Vulkan/Device.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/StagingUploads.h"
#include "Vulkan/SurfaceTable.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ipr::vulkan {

/// Prepared path segments and premultiplied fill/stroke colors for `PathFieldRasterizer`.
struct PathFieldInput {
    std::shared_ptr<const path::PathSegmentCacheEntry> segments;
    std::array<float, 4> fillColor{0, 0, 0, 0};
    std::array<float, 4> strokeColor{0, 0, 0, 0};
};

/// Execution context passed to standalone content preparation and custom content callbacks.
struct ContentContext {
    Device &device;
    FrameEncoder &encoder;
    StagingUploads &staging;
    SurfaceTable &surfaces;
    FrameMetrics *frameMetrics = nullptr;
};

/// Swaps blue and red channels in place on tightly packed 8-bit 4-channel pixels.
inline void swapBGRA8AndRGBA8(std::vector<uint8_t> &pixels) {
    for (size_t index = 0; index + 3 < pixels.size(); index += 4) {
        const uint8_t blue = pixels[index];
        pixels[index] = pixels[index + 2];
        pixels[index + 2] = blue;
    }
}

/// Vulkan execution counterpart of an `ipr::LayerContent` (`Metal/Contents/ContentRasterizer.h`).
/// References its model without owning it; `LayerRenderer` caches one per live model and prunes
/// expired entries each frame.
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

    virtual bool rendersRegions() const {
        return false;
    }

    virtual bool rendersOpaque() const {
        return false;
    }

    virtual bool overwritesFullAtlasSlot() const {
        return false;
    }

    /// Host rasterization into top-down premultiplied BGRA8 pixels (`width * height * 4` bytes).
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

    /// GPU path-field preparation at `renderScale` for shape contents.
    virtual bool preparePathField(double renderScale, PathFieldInput &input) {
        (void)renderScale;
        (void)input;
        return false;
    }

    /// Optional standalone surface (for example a mipmapped image texture or external GPU texture).
    virtual rendering::SurfaceRef standaloneSurface(Size targetPixelSize, ContentContext &context) {
        (void)targetPixelSize;
        (void)context;
        return nullptr;
    }

    /// Optional custom GPU rasterization into `targetRect` of `target`, invoked under a
    /// `FrameEncoder::RecordingSuspension` when neither `preparePathField` nor `rasterizePixels` handles the content.
    virtual bool renderCustom(
        const rendering::SurfaceRef &target,
        const Rect &targetRect,
        const std::optional<Rect> &region,
        ContentContext &context
    ) {
        (void)target;
        (void)targetRect;
        (void)region;
        (void)context;
        return false;
    }

    /// Releases cached bitmaps and standalone textures that can be rebuilt on demand.
    virtual void releaseTransientResources() {}

    /// Drops cached GPU textures whose contents were recorded into an unsubmitted frame.
    virtual void discardUnrenderedTextures() {}

    /// Allocated bytes of standalone textures retained across frames by this rasterizer.
    virtual uint64_t retainedTextureBytes() const {
        return 0;
    }
};

} // namespace ipr::vulkan
