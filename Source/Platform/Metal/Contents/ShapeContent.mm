//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Contents/ShapeContent.h"
#include "Metal/Contents/AtlasUpdateBatch.h"

namespace ipr::metal {
CGSize ShapeContent::preparedSize(double scale) {
    const auto layer = content_.layer();
    if (layer && layer->pathData() && (layer->fills() || layer->stroke())) {
        updateGeometry(*layer);
    }
    const auto size = content_.contentSize(scale);
    if (size.width <= 0 || size.height <= 0) {
        content_.setPreparationState(ipr::RenderState::Empty);
    }
    return CGSizeMake(size.width, size.height);
}

void ShapeContent::invalidate() {
    segments_.clear();
    gate_.reset();
    content_.setPreparationState(ipr::RenderState::Empty);
}

void ShapeContent::updateGeometry(const ShapeLayer &layer) {
    if (geometryRevision_ != layer.geometryRevision()) {
        invalidate();
        geometryRevision_ = layer.geometryRevision();
    }
}

PathCacheStatistics ShapeContent::pathCacheStatistics() const {
    auto layer = content_.layer();
    return {layer ? layer->topologyPreparationCount() : 0, segments_.materializationCount(), segments_.uploadCount()};
}

void ShapeContent::reportDiagnostic(const std::string &diagnostic) {
    gate_.report(ipr::DiagnosticLevel::Error, "ShapeContent",
        ipr::diagnostics::message(static_cast<const void *>(content_.layer().get()), ": ", diagnostic));
}


static simd_float4 premultiply(Color straight) {
    return simd_make_float4(straight.red * straight.alpha, straight.green * straight.alpha, straight.blue * straight.alpha, straight.alpha);
}

bool ShapeContent::rasterizeUniformFill(Color color, const StagingTarget &target, RenderContext &context) {
    if (target.width == 0 || target.height == 0 || !target.dispatches) {
        return false;
    }
    ComputeTaskDraw fill = atlasRegionFill(context, target.texture, target.originX, target.originY, target.width, target.height, premultiply(color));
    if (!fill) {
        return false;
    }
    target.dispatches->push_back(std::move(fill));
    content_.setPreparationState(ipr::RenderState::Ready);
    gate_.reset();
    return true;
}

std::optional<Color> ShapeContent::prepareSolidFill() {
    const auto layer = content_.layer();
    if (!layer || !layer->pathData()) {
        return std::nullopt;
    }
    updateGeometry(*layer);
    const auto color = layer->uniformFillColor();
    if (color) {
        content_.setPreparationState(ipr::RenderState::Ready);
        gate_.reset();
    }
    return color;
}

std::optional<RasterInputs> ShapeContent::rasterInputs() const {
    const auto layer = content_.layer();
    if (!layer) {
        return std::nullopt;
    }
    return RasterInputs{content_.revision(), layer->changeCounts()[static_cast<size_t>(ipr::LayerChange::Content)], layer->bounds()};
}

bool ShapeContent::rasterize(const StagingTarget &target, const std::optional<ipr::Rect> &region, RenderContext &context) {
    if (region && (region->size.width != target.width || region->size.height != target.height)) {
        return false;
    }
    return rasterizePixels(target, region ? region->origin : ipr::Point{0, 0}, context);
}

bool ShapeContent::rasterizePixels(const StagingTarget &target, ipr::Point origin, RenderContext &context) {
    auto layer = content_.layer();
    if (!layer || !layer->pathData()) {
        return false;
    }
    if (const auto color = layer->uniformFillColor()) {
        return rasterizeUniformFill(*color, target, context);
    }
    const double renderScale = context.renderScale;
    updateGeometry(*layer);
    std::shared_ptr<const path::PathTopology> topology = layer->topology(renderScale);
    if (!topology->ok) {
        content_.setPreparationState(ipr::RenderState::Failed);
        reportDiagnostic(topology->diagnostic);
        return false;
    }
    const NSUInteger width = target.width;
    const NSUInteger height = target.height;
    if (width == 0 || height == 0 || !target.dispatches) {
        return false;
    }
    const Point boundsOrigin = layer->bounds().origin;
    auto entry = segments_.entryForTopology(topology, { boundsOrigin.x * renderScale, boundsOrigin.y * renderScale }, false);
    if (entry->diagnostic) {
        content_.setPreparationState(ipr::RenderState::Failed);
        reportDiagnostic(*entry->diagnostic);
        return false;
    }
    id<MTLDevice> device = context.device;
    if (!context.shaderResources) {
        reportMissingRasterPipeline("pathFieldKernel");
        return false;
    }
    if (!kernel_ || kernel_->device() != device) {
        kernel_ = std::make_unique<ipr::metal::PathFieldKernel>(context.shaderResources);
    }
    // An empty region still initialises every texel (the kernel writes zero coverage).
    const size_t count = entry->segments.segments.size();
    id<MTLBuffer> segmentBuffer = segments_.bufferForEntry(entry, device);
    if (!segmentBuffer) {
        return false;
    }
    ipr::shader::PathFieldParams params = {};
    params.width = static_cast<uint32_t>(width);
    params.height = static_cast<uint32_t>(height);
    params.segmentCount = static_cast<uint32_t>(count);
    params.mode = ipr::shader::PathFieldModeCoverage;
    params.originX = static_cast<float>(origin.x);
    params.originY = static_cast<float>(origin.y);
    params.outputOriginX = target.originX;
    params.outputOriginY = target.originY;
    params.fillColor = layer->fills() ? premultiply(layer->fillColor()) : simd_make_float4(0, 0, 0, 0);
    params.strokeColor = layer->stroke() ? premultiply(layer->strokeColor()) : simd_make_float4(0, 0, 0, 0);
    ComputeTaskDraw dispatch = kernel_->dispatch(segmentBuffer, params, target.texture);
    if (!dispatch) {
        return false;
    }
    target.dispatches->push_back(std::move(dispatch));
    content_.setPreparationState(ipr::RenderState::Ready);
    gate_.reset();
    return true;
}

} // namespace ipr::metal
