//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Metal/Filters/FilterPass.h"
#include "Scene/BlurFilter.h"
#include "Metal/RenderContext.h"
#include "Diagnostics/Diagnostics.h"

namespace ipr::metal {

class BlurFilter : public FilterPass {
public:
    explicit BlurFilter(const ipr::BlurFilter &filter) : filter_(filter) {}
    std::optional<FilterOutput> apply(const FilterInputs &inputs, RenderContext &context) override;
private:
    const ipr::BlurFilter &filter_;
    ipr::DiagnosticGate gate_;
};

} // namespace ipr::metal
