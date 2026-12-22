//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Metal/Filters/FilterInputs.h"
#include "Metal/RenderContext.h"
#include "Rendering/FilterChain.h"
#include <optional>

namespace ipr::metal {

std::optional<FilterOutput> emitColorMatrixNode(const ipr::rendering::FilterChainNode &node, const RenderContent &input,
    RenderContext &context, bool inPlace);

} // namespace ipr::metal
