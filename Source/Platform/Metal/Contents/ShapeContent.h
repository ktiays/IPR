//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Metal/Contents/ContentRasterizer.h"
#include "Scene/ShapeContent.h"
#include "Metal/Shapes/PathSegmentCache.h"
#include "Metal/Shapes/PathFieldKernel.h"
#include "Rendering/RenderState.h"
#include "Metal/RenderContext.h"
#include "Diagnostics/Diagnostics.h"

namespace ipr::metal {

class ShapeContent : public ContentRasterizer {
public:
    explicit ShapeContent(ipr::ShapeContent &content) : content_(content) {}
    ipr::LayerContent &model() const override { return content_; }
    CGSize preparedSize(double scale) override;
    std::optional<Color> prepareSolidFill() override;
    bool rendersRegions() const override { return true; }
    RasterStaging rasterStaging() const override { return RasterStaging::compute; }
    bool rasterize(const StagingTarget &target, const std::optional<ipr::Rect> &region, RenderContext &context) override;
    std::optional<RasterInputs> rasterInputs() const override;
    PathCacheStatistics pathCacheStatistics() const;
    void invalidate();
private:
    /// ShapeLayer::uniformFillColor's content: the target filled with the color.
    bool rasterizeUniformFill(Color color, const StagingTarget &target, RenderContext &context);
    /// Evaluates the path's coverage for the raster pixels starting at `origin` into the target.
    bool rasterizePixels(const StagingTarget &target, ipr::Point origin, RenderContext &context);
    void updateGeometry(const ShapeLayer &layer);
    void reportDiagnostic(const std::string &diagnostic);
    ipr::ShapeContent &content_;
    PathSegmentCache segments_;
    uint64_t geometryRevision_ = 0;
    std::unique_ptr<PathFieldKernel> kernel_;
    ipr::DiagnosticGate gate_;
};

} // namespace ipr::metal
