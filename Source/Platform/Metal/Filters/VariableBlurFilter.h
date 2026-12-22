//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#import <Metal/Metal.h>
#include "Metal/Filters/FilterPass.h"
#include "Scene/VariableBlurFilter.h"
#include "Metal/RenderContext.h"
#include "Diagnostics/Diagnostics.h"
#include "Rendering/VariableBlurRender.h"
#include <string>

namespace ipr::metal {

/// Executes Core's variable blur (`rendering::VariableBlurDraw`): builds the input mip chain in one
/// compute task (base copy followed by per-level downsamples), then draws each pixel by sampling
/// its mask-weighted level of detail with optional blur fill into a pooled surface of the context's
/// drawable size. Null when a resource is missing; `failure` names it when known.
ipr::rendering::SurfaceRef drawVariableBlurSurface(
    const ipr::rendering::VariableBlurDraw &draw,
    RenderContext &context,
    std::string &failure
);

/// The variable blur's pass when it is applied directly: Core's `drawVariableBlur` against the pass's context.
class VariableBlurFilter : public FilterPass {
public:
    explicit VariableBlurFilter(const ipr::VariableBlurFilter &filter) : filter_(filter) {}
    std::optional<FilterOutput> apply(const FilterInputs &inputs, RenderContext &context) override;
private:
    const ipr::VariableBlurFilter &filter_;
    ipr::DiagnosticGate gate_;
};

} // namespace ipr::metal
