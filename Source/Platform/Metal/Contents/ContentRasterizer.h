//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Color.h"
#include "Scene/LayerContent.h"
#include "Metal/RenderContext.h"
#include <optional>
#include <vector>
#include "Rendering/RenderState.h"
#include "Metal/PixelFormat.h"

namespace ipr::metal {

inline constexpr CGSize emptyContentSize = {-1, -1};

/// What a raster is produced from, besides the render scale and the request's size and encoding
/// (which the atlas compares itself): the content's revision and, for a layer's intrinsic content,
/// the layer's content changes and bounds, which change without the content's revision.
struct RasterInputs {
    uint64_t contentRevision = 0;
    uint64_t layerContentChanges = 0;
    ipr::Rect layerBounds;

    bool operator==(const RasterInputs &) const = default;
};

/// How a content's raster reaches its atlas slot.
enum class RasterStaging : uint8_t {
    /// The content writes the slot with its own encoders (`render`, `renderRegion`): an external
    /// content, under the recording suspension.
    none,
    /// Computed by the GPU into a region of the frame's staging texture, by dispatches encoded
    /// together with the frame's other rasterizations (`AtlasUpdateBatch`).
    compute,
    /// Written by the CPU into a region of the frame's CPU-writable staging texture.
    upload,
};

/// The region of a staging texture a staged content writes its raster into; the batch copies it
/// into the slot.
struct StagingTarget {
    id<MTLTexture> texture = nil;
    uint32_t originX = 0;
    uint32_t originY = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    /// For compute staging: the content appends the dispatches that write the region, encoded in
    /// order into the frame's one atlas compute encoder. Each captures what it binds by value.
    std::vector<ComputeTaskDraw> *dispatches = nullptr;
};

/// The execution of one `ipr::LayerContent`: rasterization into atlas slots or standalone
/// textures, and the prepared state that takes. The model owns size, invalidation and the outcome
/// of the last preparation. A rasterizer references its model without owning it: the renderer
/// keeps one per live model and drops it once the model expires, so nothing but the model's
/// owners decides its lifetime.
class ContentRasterizer {
public:
    /// Drops cached textures and bitmaps that can be rebuilt from the content; called between
    /// frames under memory pressure.
    virtual void releaseTransientResources() {}

    /// Drops textures the rasterizer keeps between frames whose pixels a frame's GPU work writes,
    /// once that work did not run: the frame was abandoned before its submission
    /// (`LayerRenderer::restoreUnsubmittedFrame`) or failed on the GPU (`recoverFromFailedFrame`).
    /// A texture is stored when its frame is recorded and written when the frame is encoded and
    /// executed, so a stored texture of such a frame holds no pixels; it is made again when next
    /// requested.
    virtual void discardUnrenderedTextures() {}

    virtual ~ContentRasterizer() = default;
    virtual ipr::LayerContent &model() const = 0;
    virtual CGSize preparedSize(double scale) {
        const auto size = model().contentSize(scale);
        return CGSizeMake(size.width, size.height);
    }
    virtual CGSize preparedRasterSize(double scale) {
        const auto size = model().rasterSize(scale);
        return CGSizeMake(size.width, size.height);
    }
    /// Rasterizes the content into `atlasRect` of `texture`. A staged content does it as a batch of
    /// one (`AtlasUpdateBatch`); the renderer batches a frame's rasterizations instead.
    virtual bool render(id<MTLTexture> texture, CGRect atlasRect, RenderContext &context);
    /// The straight color the content fills its whole bounds with, when it is one color: the
    /// renderer then draws it from the color instead of rasterizing it, and the content counts as
    /// prepared.
    virtual std::optional<Color> prepareSolidFill() { return std::nullopt; }
    /// True when `renderRegion` rasterizes part of the content: a content too large for the shared
    /// atlas then holds only the region its draws read.
    virtual bool rendersRegions() const { return false; }
    /// Renders the pixels of `region` (whole pixels of the raster `render` produces, inside its
    /// extent) into `atlasRect`, which has the region's size.
    virtual bool renderRegion(id<MTLTexture> texture, CGRect atlasRect, ipr::Rect region, RenderContext &context);
    /// How the raster reaches its slot; `none` unless the content writes a staging region.
    virtual RasterStaging rasterStaging() const { return RasterStaging::none; }
    /// Writes the raster, or with `region` its pixels of `region` (whole pixels of the raster,
    /// inside its extent, of the target's size), into `target`: compute staging appends the
    /// dispatches, upload staging writes the texels now. Returns whether the raster is written; a
    /// content that fails appends nothing.
    virtual bool rasterize(const StagingTarget &target, const std::optional<ipr::Rect> &region, RenderContext &context) {
        return false;
    }
    virtual ipr::ContentEncoding encoding(double scale, id<MTLDevice> device) { return ipr::colorEncoding(); }
    virtual id<MTLTexture> standaloneTexture(CGSize targetPixelSize, RenderContext &context) { return nil; }
    virtual bool isImageContent() const { return model().isImageContent(); }
    /// Whether every texel of the last rasterization in the atlas or a dedicated texture has alpha 1,
    /// so a composite of it at opacity 1 may skip blending. False unless the rasterizer has
    /// checked its pixels.
    virtual bool rendersOpaque() const { return false; }
    /// Bytes of textures the rasterizer keeps between frames itself, outside the atlases.
    virtual uint64_t retainedTextureBytes() const { return 0; }
    virtual bool requiresHighPrecisionTexture() const { return model().requiresHighPrecisionTexture(); }
    ipr::RenderState preparationState() const { return model().preparationState(); }
    /// The inputs the raster is produced from, when the rasterizer reads nothing else; nothing when
    /// it may (an application's drawing callback).
    virtual std::optional<RasterInputs> rasterInputs() const { return std::nullopt; }
    /// Records that the renderer rasterized the content from its current inputs.
    void didRasterize() { rasterizedInputs_ = rasterInputs(); }
    /// Whether the last raster this renderer made is the one the content's current inputs produce:
    /// a layer that joins the tree again, or that a portal now replays, keeps it.
    bool rasterIsCurrent() const {
        const auto inputs = rasterInputs();
        return inputs && rasterizedInputs_ == inputs;
    }
private:
    std::optional<RasterInputs> rasterizedInputs_;
};

} // namespace ipr::metal
