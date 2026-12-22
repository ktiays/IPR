//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "Support/TestDrawList.h"
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace iprtest {

/// A projection backend for frame tests: surfaces come from `surfaces` at their requested size, and
/// each call appends to `calls` ("surface <w>x<h>", "mip <w>x<h>", "mip chain", "release",
/// "projection", "mesh", "list <n>", "group", "solid"); the last projection draw goes to `lastDraw` when given,
/// the last mesh draw to `lastMeshDraw`, with the attribution each was recorded under.
/// With `recorder`, the attribution a projection draw is recorded under goes to `projectionReason`.
class TestProjection final : public ipr::rendering::ProjectionBackend {
public:
    TestProjection(
        ipr::rendering::SurfaceRegistry &surfaces,
        std::vector<std::string> &calls,
        std::optional<ipr::rendering::ProjectionDraw> *lastDraw = nullptr,
        const ipr::rendering::FrameRecorder *recorder = nullptr,
        ipr::RenderPassReason *projectionReason = nullptr,
        std::optional<ipr::rendering::MeshDraw> *lastMeshDraw = nullptr,
        ipr::RenderPassReason *meshReason = nullptr
    ) : surfaces_(surfaces), calls_(calls), lastDraw_(lastDraw), recorder_(recorder), projectionReason_(projectionReason),
        lastMeshDraw_(lastMeshDraw), meshReason_(meshReason) {}

    bool drawable = true;

    ipr::rendering::SurfaceRef acquireSurface(size_t width, size_t height, const ipr::RenderContext &) override {
        calls_.push_back("surface " + std::to_string(width) + "x" + std::to_string(height));
        return add(width, height, 1);
    }
    ipr::rendering::SurfaceRef acquireMipmappedSurface(size_t width, size_t height, const ipr::rendering::SurfaceRef &, const ipr::RenderContext &) override {
        calls_.push_back("mip " + std::to_string(width) + "x" + std::to_string(height));
        return add(width, height, 4);
    }
    void encodeMipmapChain(std::vector<ipr::rendering::BlitStep>, size_t, size_t, const ipr::rendering::SurfaceRef &, const ipr::RenderContext &) override {
        calls_.push_back("mip chain");
    }
    void releaseSurface(const ipr::rendering::SurfaceRef &, const ipr::RenderContext &) override { calls_.push_back("release"); }
    bool canDrawProjection(const ipr::RenderContext &) override { return drawable; }
    void drawProjection(const ipr::rendering::SurfaceRef &, const ipr::rendering::ProjectionDraw &draw, const ipr::RenderContext &) override {
        if (recorder_ && projectionReason_) {
            *projectionReason_ = recorder_->attribution().reason;
        }
        calls_.push_back("projection");
        if (lastDraw_) {
            *lastDraw_ = draw;
        }
    }
    bool canDrawMesh(const ipr::RenderContext &) override { return drawable; }
    void drawMesh(const ipr::rendering::SurfaceRef &, const ipr::rendering::MeshDraw &draw, const ipr::RenderContext &) override {
        if (recorder_ && meshReason_) {
            *meshReason_ = recorder_->attribution().reason;
        }
        calls_.push_back("mesh");
        if (lastMeshDraw_) {
            *lastMeshDraw_ = draw;
        }
    }
    void drawList(const ipr::rendering::ContentList &contents, const ipr::rendering::SurfaceRef &, const ipr::rendering::CaptureTarget *, const ipr::RenderContext &) override {
        calls_.push_back("list " + std::to_string(contents.size()));
    }
    std::unique_ptr<ipr::rendering::DrawListBackend> groupLists(const ipr::RenderContext &context) override {
        calls_.push_back("group");
        return std::make_unique<TestDrawList>(context, surfaces_, calls_);
    }
    std::shared_ptr<ipr::rendering::RenderContent> materializeSolidFill(
        const std::shared_ptr<ipr::rendering::RenderContent> &content,
        const ipr::RenderContext &
    ) override {
        if (!content || !content->solidColor) {
            return content;
        }
        calls_.push_back("solid");
        auto result = std::make_shared<ipr::rendering::RenderContent>(*content);
        result->solidColor.reset();
        result->surface = add(512, 512, 1);
        result->atlasRect = result->sampleRect = {0, 0, 1, 1};
        return result;
    }
    ipr::rendering::SurfaceRef errorSurface() override { return nullptr; }
    ipr::FrameMetrics *frameMetrics() override { return nullptr; }
    void traceCaptureMap(
        const ipr::rendering::DeferredGroup &,
        const ipr::rendering::CaptureTarget &,
        size_t,
        const ipr::Rect &,
        const std::shared_ptr<ipr::rendering::RenderContent> &,
        double
    ) override {}

private:
    ipr::rendering::SurfaceRef add(size_t width, size_t height, uint32_t levels) {
        ipr::rendering::SurfaceDescription description;
        description.requestedWidth = description.allocatedWidth = width;
        description.requestedHeight = description.allocatedHeight = height;
        description.mipmapLevelCount = levels;
        description.lifetime = ipr::rendering::SurfaceLifetime::frame;
        return surfaces_.add(description, std::make_shared<int>(0));
    }

    ipr::rendering::SurfaceRegistry &surfaces_;
    std::vector<std::string> &calls_;
    std::optional<ipr::rendering::ProjectionDraw> *lastDraw_;
    const ipr::rendering::FrameRecorder *recorder_;
    ipr::RenderPassReason *projectionReason_;
    std::optional<ipr::rendering::MeshDraw> *lastMeshDraw_;
    ipr::RenderPassReason *meshReason_;
};

} // namespace iprtest
