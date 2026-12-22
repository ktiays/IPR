//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/BlurPassSequence.h"
#include "Rendering/RenderContent.h"
#include "Rendering/RenderContext.h"
#include "Scene/BlurFilter.h"
#include <optional>

namespace ipr::rendering {

/// IPR's margin of a prepared blur source beyond its far edges, in texels (`FilterChainBackend::
/// prepareBlurSource`): farther than any pass reads past a source's bounds (a narrow pass on a dilated
/// level, about 28 texels; a SIMD pass, a group and its fill, 64 texels and its radius).
inline constexpr int32_t kBlurSourceMargin = 96;

std::optional<Rect> gaussianBlurBounds(const BlurFilter &filter, const Layer *layer);

struct GaussianBlurRender {
    /// No sigma is positive: the blur is an identity and draws nothing.
    bool identity = false;
    BlurParameters parameters;
    /// The input's region the prepared source holds (`FilterChainBackend::prepareBlurSource`): its frame
    /// on the grid, limited to the destination grown by the work bounds' ⌈3 σ⌉ and `kBlurSourceMargin`.
    PixelBounds sourceBounds;
    PixelBounds destinationBounds;
};

/// Prepares a Gaussian blur of `input` by `filter` on `layer` in `context`. Sigma is the radius
/// scaled by render scale and per-axis context mapping scale; `inputBounds` and the layer's bounds
/// map through `context.mapping`, and `intermediateBitDepth` selects whether intermediate levels use
/// 16-bit floating-point storage (`blurLevelPixelFormat`). Returns none when the input or drawable
/// covers no pixel.
std::optional<GaussianBlurRender> gaussianBlurRender(
    const BlurFilter &filter,
    const Layer *layer,
    const RenderContent &input,
    const RenderContext &context
);

/// The pass sequence of `render` once its source is prepared in an allocation of `sourceAllocatedWidth` x
/// `sourceAllocatedHeight` texels.
BlurPassSequence gaussianBlurSequence(
    const GaussianBlurRender &render,
    int32_t sourceAllocatedWidth,
    int32_t sourceAllocatedHeight,
    const BlurCapabilities &capabilities
);

} // namespace ipr::rendering
