//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Metal/BackdropBuffer.h"
#include "Metal/RenderContent.h"
#include "Metal/RenderContext.h"
#include "Rendering/VariableBlurRender.h"
#include <optional>

namespace ipr::metal {

/// Executes the blur chain `chain` of `region`: a pooled mipmapped texture in the
/// destination's format, its first level copied with mirrored edges (or, without a base level, its level 1
/// at half resolution), then the downsample per level, in one compute task. The chain's origin is in the
/// region's pixels.
std::optional<BackdropChain> prepareBlurMipmap(
    const SubcontentRegion &region,
    id<MTLTexture> inputTexture,
    bool inputMipmapped,
    const rendering::VariableBlurChain &chain,
    RenderContext &context
);

} // namespace ipr::metal
