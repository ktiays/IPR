//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Metal/Metal.h>
#include "Metal/RenderContent.h"
#include "Metal/RenderContext.h"
#include "Rendering/SDFDraw.h"

namespace ipr::metal {

/// Draws Core's field draw (`rendering::sdfFieldDraw`) into `texture`, an RGBA16Float texture, in one render pass
/// cleared to (0, 0, 0, 0): each element written, united with the
/// field drawn before it or subtracted from it by reading the colour attachment (on the simulator, a copy of
/// it). False when a resource is missing.
bool drawSDFField(const ipr::rendering::SDFFieldDraw &field, id<MTLTexture> texture, RenderContext &context);

/// One SDF effect draw in Metal's form: its fragment and its uniforms' bytes.
struct SDFEffectDraw {
    NSString *fragment;
    std::vector<uint8_t> uniforms;
};

struct SDFEffectDraws {
    std::vector<SDFEffectDraw> draws;
    MTLPixelFormat format = MTLPixelFormatInvalid;
};

/// Core's effect draws (`rendering::sdfEffectDraws`) as fragments and uniforms: the glass displacement, the
/// key-fill highlight (one or two draws, or the diffuse form) or the visualization.
SDFEffectDraws encodeSDFEffectDraws(const ipr::rendering::SDFEffectDraws &effect);

/// Draws Core's effect draws reading `field` at the drawable's pixels one to one into a new pool texture the
/// size of `context`'s drawable in the draws' format, within `scissor`. Nil when a resource is missing.
id<MTLTexture> drawSDFEffect(
    const ipr::rendering::SDFEffectDraws &effect,
    const RenderContent &field,
    MTLScissorRect scissor,
    RenderContext &context
);

} // namespace ipr::metal
