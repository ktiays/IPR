//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Diagnostics/Diagnostics.h"
#include "Metal/Filters/FilterPass.h"
#include "Metal/RenderContext.h"
#include "Rendering/PointwiseFilterRender.h"

namespace ipr::metal {

/// Executes Core's pointwise filter draw (`rendering::PointwiseFilterDraw`): one full-screen pass of the
/// filter's fragment (`alphaThresholdFragment`, `alphaSmoothThresholdFragment`, `opacityPairFragment`,
/// `vibrantColorMatrixFragment`, `displacementMapFragment`, `luminanceCurveMapFragment`,
/// `chromaticAberrationFragment`) into a pooled surface of the context's drawable
/// size. Null when a resource is missing.
ipr::rendering::SurfaceRef drawPointwiseFilterSurface(const ipr::rendering::PointwiseFilterDraw &draw, RenderContext &context);

/// Composites a vibrant colour matrix's draw in place into the open pass over `group`'s destination
/// (`vibrantColorMatrixCompositeFragment`); false when it cannot be drawn.
bool compositeVibrantColorMatrix(
    const ipr::rendering::PointwiseFilterDraw &draw,
    const DeferredGroup &group,
    RenderContext &context
);

/// The pass of a built-in pointwise filter (the alpha thresholds, the opacity pair, the vibrant colour matrix,
/// the displacement map, the luminance curve map, the chromatic aberration) when it is applied directly: Core's `drawPointwiseFilter` against the pass's context.
class PointwiseFilter : public FilterPass {
public:
    explicit PointwiseFilter(const ipr::Filter &filter) : filter_(filter) {}
    std::optional<FilterOutput> apply(const FilterInputs &inputs, RenderContext &context) override;
private:
    const ipr::Filter &filter_;
    ipr::DiagnosticGate gate_;
};

} // namespace ipr::metal
