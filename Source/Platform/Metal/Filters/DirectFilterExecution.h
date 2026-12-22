//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Metal/Filters/FilterInputs.h"
#include "Metal/RenderContent.h"
#include "Metal/RenderContext.h"
#include "Rendering/FrameBuilder.h"
#include <string>

namespace ipr::metal {

/// The execution a built-in filter that runs in Core (`drawGaussianBlur`, `drawVariableBlur`, the glass) needs when its
/// pass is applied directly (`IPRBuiltInFilter`'s `applyWithInputs:context:`), outside the renderer's
/// filter chain: Core's function runs against the pass's context with the helpers the renderer's execution
/// uses. A failure the helpers describe is left in `failure`.
class DirectFilterExecution final : public ipr::rendering::FilterChainBackend {
public:
    explicit DirectFilterExecution(RenderContext &context) : context_(context) {}
    const ipr::RenderContext &context() const override { return context_; }
    std::optional<FilterOutput> applyFilter(const std::shared_ptr<ipr::Filter> &, const FilterInputs &) override {
        return std::nullopt;
    }
    std::optional<FilterOutput> drawColorMatrix(const ipr::rendering::FilterChainNode &, const RenderContent &, bool) override {
        return std::nullopt;
    }
    void releaseSurface(const ipr::rendering::SurfaceRef &surface) override { context_.releaseSurface(surface); }
    bool isPlaceholderSurface(const ipr::rendering::SurfaceRef &) const override { return false; }
    bool supportsProgrammableBlending() const override { return false; }
    ipr::DestinationPrecision destinationPrecision() const override;
    ipr::rendering::BlurCapabilities blurCapabilities() const override;
    ipr::rendering::SurfaceRef prepareBlurSource(const RenderContent &input, const ipr::rendering::PixelBounds &bounds) override;
    ipr::rendering::SurfaceRef drawBlur(const ipr::rendering::BlurDraw &blur) override;
    ipr::rendering::SurfaceRef drawVariableBlur(const ipr::rendering::VariableBlurDraw &draw) override;
    ipr::rendering::SurfaceRef drawPointwiseFilter(const ipr::rendering::PointwiseFilterDraw &draw) override;
    ipr::rendering::SurfaceRef colorMapSurface(const std::shared_ptr<const ipr::ImageSource> &source) override;
    const ipr::rendering::BackdropChain *backdropChainFor(const ipr::rendering::SurfaceRef &surface) const override;
    ipr::rendering::SurfaceRef drawGlassBackground(const ipr::rendering::GlassBackgroundFilterDraw &draw) override;
    ipr::rendering::SurfaceRef drawGlassForeground(const ipr::rendering::GlassForegroundFilterDraw &draw) override;

    std::string failure;

private:
    RenderContext &context_;
};

} // namespace ipr::metal
