//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FilterChain.h"
#include "Rendering/FilterInputs.h"
#include "Rendering/PointwiseFilterRender.h"
#include "Scene/Filter.h"
#include "WebGPU/Filters/FilterPipelines.h"
#include <functional>
#include <memory>
#include <optional>

namespace ipr::webgpu {

/// What a filter's passes execute in: the frame's encoder and uploads, the raster's scale and mapping,
/// and the output surface of the raster's size in the frame's intermediate format.
struct FilterContext {
    FilterPipelines &pipelines;
    FrameEncoder &encoder;
    UploadArena &uploads;
    uint32_t storageOffsetAlignment = 256;
    double renderScale = 1;
    /// The context mapping's scale on each axis.
    double scaleX = 1;
    double scaleY = 1;
    /// A surface for the pass's output; null when none can be acquired.
    std::function<rendering::SurfaceRef()> acquireOutput;
};

/// The WebGPU execution of one `ipr::Filter` (Metal's `metal::FilterPass`): it references its model,
/// which the caller keeps alive while it runs.
class FilterPass {
public:
    virtual ~FilterPass() = default;
    virtual std::optional<rendering::FilterOutput> apply(const rendering::FilterInputs &inputs, FilterContext &context) = 0;
};

/// The pass of an external `filter` through the WebGPU filter registry (Metal's `FilterRegistry`). Every
/// built-in filter is a Core draw, and no external filter is supported yet: null, which fails visibly.
std::unique_ptr<FilterPass> filterPassForFilter(const std::shared_ptr<Filter> &filter);

/// Executes Core's pointwise filter draw (Metal's `drawPointwiseFilterSurface`): one pass of
/// `Shaders/Filters.wgsl` into a new surface of the raster's size; null when it cannot be recorded.
rendering::SurfaceRef drawPointwiseFilter(const rendering::PointwiseFilterDraw &draw, FilterContext &context);

/// Executes a batch of vibrant colour-matrix draws into a shared cleared output surface in one
/// render pass, each draw restricted to its viewport.
bool drawVibrantBatch(
    const rendering::SurfaceRef &output,
    std::span<const rendering::BatchedPointwiseDraw> draws,
    FilterContext &context
);

/// Executes a batch of combined luminance-curve + colour-matrix draws into a shared cleared output
/// surface in one render pass, each draw restricted to its viewport.
bool drawLuminanceCurveColorMatrixBatch(
    const rendering::SurfaceRef &output,
    std::span<const rendering::BatchedPointwiseDraw> draws,
    FilterContext &context
);

/// A color-matrix node drawn into a surface of its own over its input; the in-place form needs
/// programmable blending, which WebGPU reports as unsupported.
std::optional<rendering::FilterOutput> drawColorMatrixNode(
    const rendering::FilterChainNode &node,
    const rendering::RenderContent &input,
    FilterContext &context
);

} // namespace ipr::webgpu
