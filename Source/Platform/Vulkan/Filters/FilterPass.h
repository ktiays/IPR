//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FilterChain.h"
#include "Rendering/FilterInputs.h"
#include "Rendering/PointwiseFilterRender.h"
#include "Scene/Filter.h"
#include "Vulkan/Filters/FilterPipelines.h"
#include <functional>
#include <memory>
#include <optional>

namespace ipr::vulkan {

/// Execution context supplied to built-in pointwise filters and registered external `FilterPass`es.
struct FilterContext {
    FilterPipelines &pipelines;
    FrameEncoder &encoder;
    DescriptorArena &descriptors;
    UploadArena &uploads;
    Device &device;
    uint32_t storageOffsetAlignment = 256;
    double renderScale = 1.0;
    double scaleX = 1.0;
    double scaleY = 1.0;
    std::function<rendering::SurfaceRef()> acquireOutput;
};

/// Vulkan execution counterpart of an external `ipr::Filter` (`Metal/Filters/FilterPass.h`).
class FilterPass {
public:
    virtual ~FilterPass() = default;
    virtual std::optional<rendering::FilterOutput> apply(
        const rendering::FilterInputs &inputs,
        FilterContext &context
    ) = 0;
};

rendering::SurfaceRef drawPointwiseFilter(
    const rendering::PointwiseFilterDraw &draw,
    FilterContext &context
);

bool drawVibrantBatch(
    const rendering::SurfaceRef &output,
    std::span<const rendering::BatchedPointwiseDraw> draws,
    FilterContext &context
);

bool drawLuminanceCurveColorMatrixBatch(
    const rendering::SurfaceRef &output,
    std::span<const rendering::BatchedPointwiseDraw> draws,
    FilterContext &context
);

std::optional<rendering::FilterOutput> drawColorMatrixNode(
    const rendering::FilterChainNode &node,
    const rendering::RenderContent &input,
    FilterContext &context
);

} // namespace ipr::vulkan
