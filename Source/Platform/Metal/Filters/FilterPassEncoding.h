//
//  Created by ktiays on 2026/9/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Rendering/FrameMetrics.h"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <simd/simd.h>
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include "Metal/Shaders/ShaderTypes.h"
#include "Metal/RenderContent.h"

NS_ASSUME_NONNULL_BEGIN

namespace ipr::metal {

/// A pooled texture whose valid extent sits at its top-left; the pool may hand out a larger one.
/// One full-screen pass over the shared quad. `uniforms` is bound as fragment buffer 0; the
/// auxiliary binding, when given as bytes or as a buffer, is bound as fragment buffer 1.
struct FullScreenPass {
    id<MTLRenderPipelineState> pipeline;
    id<MTLTexture> target;
    std::vector<id<MTLTexture>> textures;
    id<MTLSamplerState> sampler;
    const void *uniforms;
    NSUInteger uniformsLength;
    const void *_Nullable auxiliaryBytes = nullptr;
    NSUInteger auxiliaryLength = 0;
    id<MTLBuffer> _Nullable auxiliaryBuffer = nil;
    /// Bound as fragment sampler 1 when given: the sampler a pass reads a field with.
    id<MTLSamplerState> _Nullable fieldSampler = nil;
    /// With `outsidePipeline`, only these target pixels run `pipeline`; the rest of the target
    /// runs `outsidePipeline` with the same bindings.
    std::optional<MTLScissorRect> support;
    id<MTLRenderPipelineState> _Nullable outsidePipeline = nil;
    /// The pass loads the target and draws over it (an in-place stage reading it by programmable
    /// blending) instead of writing every pixel.
    bool loadsTarget = false;
};

/// Validates and adds a pointwise backdrop draw to the target's open pass (opening one that loads it
/// if none is open): the draw binds placement at buffer 1 and the context's composite clips at
/// buffer 2, then `draw` binds the effect's inputs and uniforms and draws one quad. `inputs` are the
/// textures `draw` reads. False when the composition cannot be drawn; nothing is added then.
bool encodeBackdropComposition(
    NSString *fragment,
    id<MTLTexture> target,
    const DeferredGroup &group,
    RenderContext &context,
    std::initializer_list<id<MTLTexture>> inputs,
    std::function<void(id<MTLRenderCommandEncoder>)> draw
);

/// Encodes `pass` into `commandBuffer`; every pixel of the target is written (or, with `loadsTarget`,
/// drawn over).
void encodeFullScreenPass(const FullScreenPass &pass, id<MTLBuffer> quad, id<MTLCommandBuffer> commandBuffer, ipr::FrameMetrics *_Nullable metrics = nullptr);

/// A color filter's pass over the drawable into a new target in the frame's intermediate format: `textures` from index 0
/// through `fragment`, `uniforms` at buffer 0. Returns nil when a resource is missing.
id<MTLTexture> _Nullable encodeColorFilterPass(RenderContext &context, std::vector<id<MTLTexture>> textures, NSString *fragment, const void *uniforms, NSUInteger uniformsLength, bool mipmappedSampling);

/// The same pass for `input`, storing its region in `uniforms.input` first. Returns nil when the
/// input covers no pixels.
template <typename Uniforms>
id<MTLTexture> _Nullable encodeColorFilterPass(RenderContext &context, const RenderContent &input, NSString *fragment, Uniforms &uniforms, bool mipmappedSampling = true) {
    const SubcontentRegion region = ipr::metal::contentRegion(input, context.renderScale);
    if (!(region.framePixelWidth > 0) || !(region.framePixelHeight > 0)) {
        return nil;
    }
    uniforms.input = region.inputRegion();
    return encodeColorFilterPass(context, {ipr::metal::texture(input.surface)}, fragment, &uniforms, sizeof(uniforms), mipmappedSampling && input.mipmapped);
}

} // namespace ipr::metal

NS_ASSUME_NONNULL_END
