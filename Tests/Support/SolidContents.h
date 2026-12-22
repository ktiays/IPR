//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/ContentAtlases.h"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace iprtest {

/// A content backend for frame tests: a layer named "content" has a content, prepared at its bounds'
/// size and drawn from a red solid fill; no other layer has one. Execution does nothing. With `calls`
/// set, each content source lookup (`preparationState`) appends "content <node>" (node from `nodeOf`)
/// and each atlas update appends "beginAtlasUpdate" and "endAtlasUpdate".
class SolidContents final : public ipr::rendering::ContentBackend {
public:
    std::vector<std::string> *calls = nullptr;
    std::function<size_t(const ipr::Layer *)> nodeOf;

    ipr::rendering::ContentHandle contentForLayer(const std::shared_ptr<ipr::Layer> &layer) override {
        if (!layer || layer->name() != std::optional<std::string>("content")) {
            return nullptr;
        }
        auto &handle = handles_[layer.get()];
        if (!handle) {
            handle = std::make_shared<const ipr::Layer *>(layer.get());
        }
        return handle;
    }
    ipr::Size preparedSize(const ipr::rendering::ContentHandle &content, double scale) override {
        const auto &bounds = layer(content)->bounds();
        return {bounds.size.width * scale, bounds.size.height * scale};
    }
    ipr::Size preparedRasterSize(const ipr::rendering::ContentHandle &content, double scale) override {
        return preparedSize(content, scale);
    }
    std::optional<ipr::Color> prepareSolidFill(const ipr::rendering::ContentHandle &) override {
        return ipr::Color{1, 0, 0, 1};
    }
    bool isImageContent(const ipr::rendering::ContentHandle &) override { return false; }
    bool requiresHighPrecisionTexture(const ipr::rendering::ContentHandle &) override { return false; }
    bool rendersRegions(const ipr::rendering::ContentHandle &) override { return false; }
    ipr::RenderState preparationState(const ipr::rendering::ContentHandle &content) override {
        if (calls && nodeOf) {
            calls->push_back("content " + std::to_string(nodeOf(layer(content))));
        }
        return ipr::RenderState::Ready;
    }
    bool rendersOpaque(const ipr::rendering::ContentHandle &) override { return false; }
    ipr::rendering::SurfaceRef standaloneSurface(const ipr::rendering::ContentHandle &, ipr::Size, const ipr::RenderContext &) override {
        return nullptr;
    }
    ipr::rendering::SurfaceRef acquireContentSurface(size_t, size_t, ipr::PixelFormat) override { return nullptr; }
    bool drawEncodedContent(const ipr::rendering::ContentHandle &, const ipr::rendering::EncodedContentDraw &) override {
        return false;
    }
    ipr::rendering::SurfaceRef allocateContentSurface(ipr::rendering::AtlasKind, size_t, size_t) override { return nullptr; }
    void clearRects(const ipr::rendering::SurfaceRef &, const std::vector<ipr::Rect> &) override {}
    void copyContentSurface(const ipr::rendering::SurfaceRef &, const ipr::rendering::SurfaceRef &) override {}
    bool moveWindowPixels(
        const ipr::rendering::SurfaceRef &,
        const ipr::rendering::SurfaceRef &,
        const ipr::Rect &,
        const ipr::Rect &,
        const ipr::Rect &
    ) override {
        return false;
    }
    void beginAtlasUpdate() override {
        if (calls) {
            calls->push_back("beginAtlasUpdate");
        }
    }
    void endAtlasUpdate() override {
        if (calls) {
            calls->push_back("endAtlasUpdate");
        }
    }
    void rasterize(
        const ipr::rendering::ContentHandle &,
        const ipr::rendering::SurfaceRef &,
        const ipr::Rect &,
        const std::optional<ipr::Rect> &,
        std::function<void(bool)> completion
    ) override {
        completion(false);
    }
    void retireSurface(const ipr::rendering::SurfaceRef &) override {}
    void traceAtlasRefresh(
        const ipr::rendering::ContentHandle &,
        const ipr::rendering::AtlasSlot &,
        const ipr::rendering::AtlasSlotRequest &,
        bool,
        bool
    ) override {}

private:
    static const ipr::Layer *layer(const ipr::rendering::ContentHandle &content) {
        return *static_cast<const ipr::Layer *const *>(content.get());
    }
    std::unordered_map<const ipr::Layer *, ipr::rendering::ContentHandle> handles_;
};

} // namespace iprtest
