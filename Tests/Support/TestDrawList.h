//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include <memory>
#include <string>
#include <vector>

namespace iprtest {

/// A raster's execution for frame tests: pooled surfaces from `surfaces` at their requested size, no
/// filter or field drawn, each draw list appended to `calls` ("raster list <n>").
class TestRaster final : public ipr::rendering::RasterExecution {
public:
    TestRaster(const ipr::RenderContext &context, ipr::rendering::SurfaceRegistry &surfaces, std::vector<std::string> &calls)
        : context_(context), surfaces_(surfaces), calls_(calls) {}

    const ipr::RenderContext &context() const override { return context_; }
    std::optional<ipr::rendering::FilterOutput> applyFilter(const std::shared_ptr<ipr::Filter> &, const ipr::rendering::FilterInputs &) override {
        calls_.push_back("filter");
        return std::nullopt;
    }
    std::optional<ipr::rendering::FilterOutput> drawColorMatrix(
        const ipr::rendering::FilterChainNode &,
        const ipr::rendering::RenderContent &,
        bool
    ) override {
        return std::nullopt;
    }
    void releaseSurface(const ipr::rendering::SurfaceRef &) override {}
    bool isPlaceholderSurface(const ipr::rendering::SurfaceRef &) const override { return false; }
    bool supportsProgrammableBlending() const override { return true; }
    ipr::rendering::SurfaceRef acquireRasterSurface() override {
        return add((size_t)context_.drawablePixelSize.width, (size_t)context_.drawablePixelSize.height);
    }
    void drawList(const ipr::rendering::ContentList &contents, const ipr::rendering::SurfaceRef &, const ipr::rendering::CaptureTarget *) override {
        calls_.push_back("raster list " + std::to_string(contents.size()));
    }
    ipr::rendering::SurfaceRef copyOutput(const ipr::rendering::OutputCopy &) override { return nullptr; }
    ipr::rendering::SurfaceRef acquireFieldSurface(size_t, size_t) override {
        return nullptr;
    }
    ipr::rendering::SurfaceRef allocateRetainedFieldSurface(const ipr::rendering::PixelBounds &) override {
        return nullptr;
    }
    bool drawSDFField(const ipr::rendering::SDFFieldDraw &, const ipr::rendering::SurfaceRef &) override {
        return false;
    }
    ipr::DestinationPrecision destinationPrecision() const override {
        return ipr::DestinationPrecision::Unknown;
    }
    ipr::rendering::SurfaceRef prepareBlurSource(const ipr::rendering::RenderContent &, const ipr::rendering::PixelBounds &) override {
        return nullptr;
    }
    ipr::rendering::BlurCapabilities blurCapabilities() const override {
        return {};
    }
    ipr::rendering::SurfaceRef drawBlur(const ipr::rendering::BlurDraw &) override {
        return nullptr;
    }
    ipr::rendering::SurfaceRef drawVariableBlur(const ipr::rendering::VariableBlurDraw &) override {
        return nullptr;
    }
    const ipr::rendering::BackdropChain *backdropChainFor(const ipr::rendering::SurfaceRef &) const override {
        return nullptr;
    }
    ipr::rendering::SurfaceRef drawPointwiseFilter(const ipr::rendering::PointwiseFilterDraw &) override {
        return nullptr;
    }
    ipr::rendering::SurfaceRef drawGlassBackground(const ipr::rendering::GlassBackgroundFilterDraw &) override {
        return nullptr;
    }
    ipr::rendering::SurfaceRef drawGlassForeground(const ipr::rendering::GlassForegroundFilterDraw &) override {
        return nullptr;
    }
    ipr::rendering::SurfaceRef drawSDFEffect(
        const ipr::rendering::SDFEffectDraws &,
        const ipr::rendering::RenderContent &,
        const std::array<uint32_t, 4> &,
        const ipr::RenderContext &
    ) override {
        return nullptr;
    }

private:
    ipr::rendering::SurfaceRef add(size_t width, size_t height) {
        ipr::rendering::SurfaceDescription description;
        description.requestedWidth = description.allocatedWidth = width;
        description.requestedHeight = description.allocatedHeight = height;
        description.lifetime = ipr::rendering::SurfaceLifetime::frame;
        return surfaces_.add(description, std::make_shared<int>(0));
    }

    ipr::RenderContext context_;
    ipr::rendering::SurfaceRegistry &surfaces_;
    std::vector<std::string> &calls_;
};

/// A draw list's backend for frame tests that only need a group drawn: no composite pipeline, no pass,
/// surfaces from `surfaces`, nothing captured; groups and lists drawn are appended to `calls`
/// ("group list <n>", "capture copy", "in place").
class TestDrawList final : public ipr::rendering::DrawListBackend {
public:
    TestDrawList(const ipr::RenderContext &context, ipr::rendering::SurfaceRegistry &surfaces, std::vector<std::string> &calls)
        : context_(context), surfaces_(surfaces), calls_(calls) {}

    const ipr::RenderContext &context() const override { return context_; }
    bool canDrawComposites() override { return false; }
    bool hasOpenPass() const override { return false; }
    void drawCompositeRun(ipr::rendering::CompositeBatcher &, ipr::rendering::CompositeRun &, ipr::rendering::LoadAction) override {}
    void endPass() override {}
    void releaseSurface(const ipr::rendering::SurfaceRef &) override {}
    uint64_t allocatedBytes(const ipr::rendering::SurfaceRef &) const override { return 0; }
    ipr::rendering::SurfaceRef acquireDrawableSurface(size_t width, size_t height) override { return add(width, height); }
    void drawNestedList(const ipr::rendering::DrawListRequest &, const std::optional<ipr::rendering::GroupSurfaceLayout> &) override {}
    ipr::rendering::SurfaceRef errorSurface() override { return nullptr; }
    bool isTargetSampleable() override { return true; }
    bool supportsProgrammableBlending() const override { return true; }
    bool supportsCornerMaskAttachment() override { return false; }
    bool hasAliasedCornerMaskPipelines() override { return false; }
    bool hasPackedCornerMaskPipelines(ipr::rendering::CornerMaskRestore) override { return false; }
    ipr::rendering::OpenPassIdentity openPass() const override { return {}; }
    bool openLoadingPass() override { return false; }
    ipr::rendering::SurfaceRef saveCornerRegions(size_t, size_t, const std::vector<ipr::rendering::CornerMaskSave> &, uint64_t) override {
        return nullptr;
    }
    bool encodeCornerMaskIndices(const ipr::rendering::CornerMaskIndices &) override { return false; }
    void drawCornerMaskCopy(const ipr::rendering::CornerMaskDraw &) override {}
    void drawCornerMaskRestore(const ipr::rendering::CornerMaskDraw &, const ipr::rendering::SurfaceRef &) override {}
    std::unique_ptr<ipr::rendering::RasterExecution> groupExecution(
        const ipr::RenderContext &layout,
        const ipr::rendering::BackdropChain *,
        const ipr::rendering::SurfaceRef &
    ) override {
        return std::make_unique<TestRaster>(layout, surfaces_, calls_);
    }
    void drawGroupList(
        const ipr::rendering::DrawListRequest &request,
        const ipr::RenderContext &,
        const ipr::rendering::BackdropChain *,
        const ipr::rendering::SurfaceRef &
    ) override {
        calls_.push_back("group list " + std::to_string(request.contents ? request.contents->size() : 0));
    }
    bool compositeVibrantColorMatrix(
        const ipr::rendering::PointwiseFilterDraw &,
        const ipr::rendering::DeferredGroup &,
        const ipr::RenderContext &
    ) override {
        calls_.push_back("in place");
        return true;
    }
    std::unique_ptr<ipr::rendering::ProjectionBackend> projection() override { return nullptr; }
    bool supportsImageBlocks() override { return false; }
    ipr::rendering::SurfaceRef acquireCaptureSurface(size_t width, size_t height, ipr::rendering::BackdropCopyForm) override {
        return add(width, height);
    }
    bool encodeBackdropCopy(const ipr::rendering::BackdropCopy &) override {
        calls_.push_back("capture copy");
        return true;
    }
    std::optional<ipr::rendering::BackdropChain> prepareGlassChain(
        const ipr::rendering::SurfaceRef &,
        const ipr::rendering::PixelBounds &,
        const ipr::rendering::VariableBlurChain &
    ) override {
        return std::nullopt;
    }
    void retainForPersistentUse(const ipr::rendering::SurfaceRef &) override {}
    void returnFromPersistentUse(const ipr::rendering::SurfaceRef &) override {}
    void traceAccumulatedCapture(
        const ipr::rendering::DeferredGroup &,
        const ipr::rendering::CaptureTarget &,
        size_t,
        size_t,
        const ipr::rendering::SurfaceRef &,
        const ipr::rendering::PixelEdges &
    ) override {}
    bool tracesGroups() const override { return false; }
    void traceGroup(const ipr::rendering::DeferredGroup &, bool, uint64_t, uint64_t, bool) override {}

private:
    ipr::rendering::SurfaceRef add(size_t width, size_t height) {
        ipr::rendering::SurfaceDescription description;
        description.requestedWidth = description.allocatedWidth = width;
        description.requestedHeight = description.allocatedHeight = height;
        description.lifetime = ipr::rendering::SurfaceLifetime::frame;
        return surfaces_.add(description, std::make_shared<int>(0));
    }

    ipr::RenderContext context_;
    ipr::rendering::SurfaceRegistry &surfaces_;
    std::vector<std::string> &calls_;
};

} // namespace iprtest
