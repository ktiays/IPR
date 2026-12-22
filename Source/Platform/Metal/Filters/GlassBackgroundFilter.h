//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Metal/Filters/FilterPass.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Metal/RenderContext.h"
#include "Metal/Shaders/ShaderTypes.h"
#include "Diagnostics/Diagnostics.h"
#include "Rendering/GlassDraw.h"
#include <string>

namespace ipr::metal {

/// Executes Core's glass background (`rendering::GlassBackgroundFilterDraw`): the chain of its input when it
/// asks for one (`prepareBlurMipmap`), then one draw of `glassBackground` or `glassBackgroundSDF` in its
/// variant and the device's precision family, into a pooled surface of the context's drawable size. Null when
/// a resource is missing; `failure` names it when known.
ipr::rendering::SurfaceRef drawGlassBackgroundSurface(
    const ipr::rendering::GlassBackgroundFilterDraw &draw,
    RenderContext &context,
    std::string &failure
);

/// The glass background's pass when it is applied directly: Core's `drawGlassBackground` against the pass's
/// context.
class GlassBackgroundFilter : public FilterPass {
public:
    explicit GlassBackgroundFilter(const ipr::GlassBackgroundFilter &filter) : filter_(filter) {}
    std::optional<FilterOutput> apply(const FilterInputs &inputs, RenderContext &context) override;
private:
    const ipr::GlassBackgroundFilter &filter_;
    ipr::DiagnosticGate gate_;
};
} // namespace ipr::metal
