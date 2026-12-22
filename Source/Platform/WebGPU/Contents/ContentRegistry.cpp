//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/Contents/ContentRasterizer.h"
#include "Diagnostics/Diagnostics.h"
#include "Scene/EncodedContent.h"
#include "Scene/ImageContent.h"
#include "WebGPU/Contents/EncodedContent.h"
#include "Scene/LayerOutput.h"
#include "Scene/ShapeContent.h"
#include "Scene/ShapeLayer.h"
#include <string>

namespace ipr::webgpu {

namespace {

/// A content model this backend cannot draw yet: reported once and failed, so Core shows it.
class UnsupportedContent final : public ContentRasterizer {
public:
    explicit UnsupportedContent(LayerContent &content) : content_(content) {
        IPR_REPORT_ERROR("WebGPU", "content has no WebGPU implementation yet; content not drawn");
        content_.setPreparationState(RenderState::Failed);
    }
    LayerContent &model() const override { return content_; }

private:
    LayerContent &content_;
};

std::array<float, 4> premultiplied(Color color) {
    return {color.red * color.alpha, color.green * color.alpha, color.blue * color.alpha, color.alpha};
}

/// A shape layer's content (`ipr::ShapeContent`, Metal's `metal::ShapeContent`). A shape that is one
/// color over its bounds (`ShapeLayer::uniformFillColor`, every background color) is drawn from its
/// color; any other is rasterized by the path field kernel from the segments Core's path cache
/// prepares (Metal's `ShapeContent::rasterizePixels`).
class ShapeContent final : public ContentRasterizer {
public:
    explicit ShapeContent(ipr::ShapeContent &content) : content_(content) {}
    LayerContent &model() const override { return content_; }

    Size preparedSize(double scale) override {
        const Size size = content_.contentSize(scale);
        if (size.width <= 0 || size.height <= 0) {
            content_.setPreparationState(RenderState::Empty);
        }
        return size;
    }

    std::optional<Color> prepareSolidFill() override {
        const auto layer = content_.layer();
        if (!layer || !layer->pathData()) {
            return std::nullopt;
        }
        updateGeometry(*layer);
        const auto color = layer->uniformFillColor();
        if (color) {
            content_.setPreparationState(RenderState::Ready);
            gate_.reset();
        }
        return color;
    }

    bool preparePathField(double renderScale, PathFieldInput &input) override {
        const auto layer = content_.layer();
        if (!layer || !layer->pathData()) {
            return false;
        }
        updateGeometry(*layer);
        const std::shared_ptr<const path::PathTopology> topology = layer->topology(renderScale);
        if (!topology || !topology->ok) {
            content_.setPreparationState(RenderState::Failed);
            report(topology ? topology->diagnostic : std::string("path topology is unavailable"));
            return false;
        }
        const Point origin = layer->bounds().origin;
        auto entry = segments_.entryForTopology(topology, {origin.x * renderScale, origin.y * renderScale}, false);
        if (entry->diagnostic) {
            content_.setPreparationState(RenderState::Failed);
            report(*entry->diagnostic);
            return false;
        }
        input.segments = entry;
        input.fillColor = layer->fills() ? premultiplied(layer->fillColor()) : std::array<float, 4>{0, 0, 0, 0};
        input.strokeColor = layer->stroke() ? premultiplied(layer->strokeColor()) : std::array<float, 4>{0, 0, 0, 0};
        content_.setPreparationState(RenderState::Ready);
        gate_.reset();
        return true;
    }

private:
    /// A new geometry revision invalidates the cached segments (Metal's `updateGeometry`).
    void updateGeometry(const ShapeLayer &layer) {
        if (geometryRevision_ != layer.geometryRevision()) {
            segments_.clear();
            gate_.reset();
            geometryRevision_ = layer.geometryRevision();
        }
    }

    void report(const std::string &diagnostic) {
        gate_.report(DiagnosticLevel::Error, "ShapeContent",
            diagnostics::message(static_cast<const void *>(content_.layer().get()), ": ", diagnostic));
    }

    ipr::ShapeContent &content_;
    path::PathSegmentCache<> segments_;
    uint64_t geometryRevision_ = 0;
    DiagnosticGate gate_;
};

/// An image (`ipr::ImageContent`, Metal's `metal::ImageContent`): its source rasterizes premultiplied
/// BGRA8 pixels on the host, which the atlas update stages and copies into the slot. The mipmapped
/// standalone texture Metal makes for an image drawn at less than half its size is not supported yet;
/// such an image is drawn from its atlas slot, minified by bilinear sampling.
class ImageContent final : public ContentRasterizer {
public:
    explicit ImageContent(ipr::ImageContent &content) : content_(content) {}
    LayerContent &model() const override { return content_; }
    bool rendersRegions() const override { return content_.rasterizesRegions(); }
    bool rendersOpaque() const override { return opaque_; }

    bool rasterizePixels(size_t width, size_t height, const std::optional<Rect> &region, std::vector<uint8_t> &pixels) override {
        opaque_ = false;
        if (width == 0 || height == 0 || !content_.source()) {
            return false;
        }
        if (region) {
            if (region->size.width != width || region->size.height != height) {
                return false;
            }
            return content_.copyRegionPixels(*region, pixels) && pixels.size() >= width * height * 4;
        }
        if (!content_.copyPixels(width, height, pixels) || pixels.size() < width * height * 4) {
            return false;
        }
        // An opaque source vouches for its pixels only once they are checked (Metal's `allPixelsOpaque`).
        opaque_ = content_.source()->isOpaque();
        for (size_t index = 3; opaque_ && index < pixels.size(); index += 4) {
            opaque_ = pixels[index] == 255;
        }
        return true;
    }

private:
    ipr::ImageContent &content_;
    bool opaque_ = false;
};

} // namespace

std::shared_ptr<ContentRasterizer> rasterizerForContent(const std::shared_ptr<LayerContent> &content) {
    if (!content) {
        return nullptr;
    }
    // One row per built-in model, as in Metal's registry.
    if (dynamic_cast<LayerOutputContent *>(content.get())) {
        return nullptr;
    }
    if (auto *image = dynamic_cast<ipr::ImageContent *>(content.get())) {
        return std::make_shared<ImageContent>(*image);
    }
    if (auto *shape = dynamic_cast<ipr::ShapeContent *>(content.get())) {
        return std::make_shared<ShapeContent>(*shape);
    }
    if (auto *encoded = dynamic_cast<ipr::EncodedContent *>(content.get())) {
        return std::make_shared<EncodedContent>(*encoded);
    }
    return std::make_shared<UnsupportedContent>(*content);
}

} // namespace ipr::webgpu
