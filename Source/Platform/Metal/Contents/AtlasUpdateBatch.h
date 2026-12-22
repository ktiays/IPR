//
//  Created by ktiays on 2026/10/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Metal/Contents/ContentRasterizer.h"
#include "Metal/RenderContext.h"
#include <functional>
#include <optional>
#include <vector>

namespace ipr::metal {

/// Reports, once per kernel, that a pipeline a content's rasterization needs is unavailable.
void reportMissingRasterPipeline(const char *function);

/// The dispatch of `atlasRegionFillKernel` writing `color` (premultiplied) over `width` x `height`
/// texels of `texture` at (`x`, `y`); empty without the pipeline, which is reported. Captures by
/// value.
ComputeTaskDraw atlasRegionFill(
    const RenderContext &context,
    id<MTLTexture> texture,
    uint32_t x,
    uint32_t y,
    uint32_t width,
    uint32_t height,
    simd_float4 color
);

/// The atlas rasterizations of one frame. Staged contents
/// write regions of one staging texture per pixel format: computed rasters by dispatches that share
/// one compute encoder, uploads through one CPU-writable texture. One blit encoder then copies each
/// region into its slot, an exact slot rectangle. A computed raster's kernels write every texel of
/// its region, and only the regions of rasters that succeeded are copied; the rest of a staging
/// texture is neither written nor read. A staging texture is never a blit's destination. A content
/// that is not staged (an external one) writes its slot when it is added, as before.
class AtlasUpdateBatch {
public:
    using Completion = std::function<void(bool rasterized)>;

    /// `maxDimension` bounds a staging texture's sides. With `fallsBackToSingleBatches`, the
    /// members of a staging page that cannot be acquired are rasterized each through a batch of one
    /// (`ContentRasterizer::render`), which itself does not fall back.
    explicit AtlasUpdateBatch(int maxDimension, bool fallsBackToSingleBatches = true)
        : maxDimension_(maxDimension), fallsBackToSingleBatches_(fallsBackToSingleBatches) {}

    /// Rasterizes `content` (its whole raster, or `region` of it) into `rect` of `destination`.
    /// A content that is not staged writes now. `completion` runs with the result in `encode`, for
    /// every content in the order they were added, on this thread before `encode` returns; it is
    /// never recorded for later encoding.
    void add(
        ContentRasterizer &content,
        id<MTLTexture> destination,
        CGRect rect,
        std::optional<ipr::Rect> region,
        RenderContext &context,
        Completion completion
    );

    /// Lays out and acquires the staging textures, has every staged content write its region,
    /// records the compute task and the copy task, and runs the completions. The batch is empty
    /// afterwards.
    void encode(RenderContext &context);

private:
    struct Item {
        ContentRasterizer *content = nullptr;
        RasterStaging staging = RasterStaging::none;
        id<MTLTexture> destination = nil;
        MTLOrigin destinationOrigin = {0, 0, 0};
        uint32_t width = 0;
        uint32_t height = 0;
        std::optional<ipr::Rect> region;
        Completion completion;
        /// The result of a content that wrote its slot when it was added.
        bool rendered = false;
    };

    int maxDimension_;
    bool fallsBackToSingleBatches_;
    std::vector<Item> items_;
};

} // namespace ipr::metal
