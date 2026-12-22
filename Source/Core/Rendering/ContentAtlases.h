//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Diagnostics/Diagnostics.h"
#include "Rendering/AtlasPolicy.h"
#include "Rendering/RenderContext.h"
#include "Rendering/RenderState.h"
#include "Scene/Color.h"
#include "Scene/Layer.h"
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ipr::rendering {

// Where layer contents are drawn from: the
// shared atlases, dedicated surfaces and windows, standalone surfaces and solid fills. Core decides
// what each content is drawn from and when it is rasterized; the backend executes (surfaces,
// clears, copies, rasterization through its content registry).

/// The backend's rasterizer of a layer content, an identity Core never interprets.
using ContentHandle = std::shared_ptr<void>;

struct EncodedContentDraw;

/// What a layer's content preparation found this frame: the content's rasterizer, and whether it is
/// drawn from a raster (listed for the atlases) or from a solid fill (its premultiplied color).
struct PreparedContent {
    ContentHandle content;
    bool rastered = false;
    bool encoded = false;
    uint8_t edgeMask = 0;
    ContentFilter minification = ContentFilter::Linear;
    ContentFilter magnification = ContentFilter::Linear;
    std::optional<std::array<double, 4>> solidFill;
};

/// What the content storage reads from the backend's contents and has it execute.
class ContentBackend {
public:
    virtual ~ContentBackend() = default;

    // MARK: Facts

    /// The rasterizer that draws `layer`'s content; null when none does (an SDF layer, a layer
    /// output reference, no content).
    virtual ContentHandle contentForLayer(const std::shared_ptr<Layer> &layer) = 0;
    /// The content's prepared size and raster size at `scale`, in pixels.
    virtual Size preparedSize(const ContentHandle &content, double scale) = 0;
    virtual Size preparedRasterSize(const ContentHandle &content, double scale) = 0;
    /// The straight color the content fills its bounds with, when it is one color.
    virtual std::optional<Color> prepareSolidFill(const ContentHandle &content) = 0;
    virtual bool isImageContent(const ContentHandle &content) = 0;
    virtual bool requiresHighPrecisionTexture(const ContentHandle &content) = 0;
    /// The content rasterizes regions of itself (a dedicated slot then holds a window).
    virtual bool rendersRegions(const ContentHandle &content) = 0;
    virtual RenderState preparationState(const ContentHandle &content) = 0;
    /// Every texel of the content's last rasterization has alpha 1.
    virtual bool rendersOpaque(const ContentHandle &content) = 0;

    // MARK: Execution

    /// The content's standalone surface for a target of `targetPixelSize` in `context`; null when
    /// the content supplies none.
    virtual bool providesStandaloneSurfaces() const { return true; }

    virtual SurfaceRef standaloneSurface(const ContentHandle &content, Size targetPixelSize, const RenderContext &context) = 0;
    /// A pooled surface of `width` × `height` texels of `format` that a render pass draws into and later
    /// passes sample: an encoded content's surface (`EncodedContentDraw`). Null when it cannot be
    /// allocated or the backend has no such format; the pool takes it back at the frame's end.
    virtual SurfaceRef acquireContentSurface(size_t width, size_t height, PixelFormat format) = 0;
    /// Records the render task of an encoded content (`EncodedContentDraw`): one draw operation that
    /// clears `draw.target`, runs the encoder registered for the content in the backend and stores the
    /// result, attributed to the recorder's current attribution. False, with nothing recorded, when the
    /// backend cannot run it (no encoder registered for the content); the content then fails visibly.
    virtual bool drawEncodedContent(const ContentHandle &content, const EncodedContentDraw &draw) = 0;
    /// A new surface of `kind` and `width` × `height` texels, outside the frame pool and cleared;
    /// null when it cannot be allocated.
    virtual SurfaceRef allocateContentSurface(AtlasKind kind, size_t width, size_t height) = 0;
    /// Clears `rects` of `surface` to zero.
    virtual void clearRects(const SurfaceRef &surface, const std::vector<Rect> &rects) = 0;
    /// Whether rasterizing `content` into a shared atlas slot overwrites every texel of its slot
    /// rect, so a reused slot needs no prior zero clear before immediate rasterization.
    virtual bool overwritesFullAtlasSlot(const ContentHandle &) const { return false; }
    /// Copies all of `from` to the origin of `to`.
    virtual void copyContentSurface(const SurfaceRef &from, const SurfaceRef &to) = 0;
    /// Moves the pixels of `kept`, held by `from` as the raster pixels of `fromWindow`, to where
    /// `to` holds them as `toWindow`'s; false when it cannot.
    virtual bool moveWindowPixels(const SurfaceRef &from, const SurfaceRef &to, const Rect &fromWindow, const Rect &toWindow, const Rect &kept) = 0;
    /// Starts and ends one frame's atlas update: rasterizations are batched between them.
    virtual void beginAtlasUpdate() = 0;
    virtual void endAtlasUpdate() = 0;
    /// Rasterizes `content` (or its `region`) into `targetRect` of `target`; `completion` receives
    /// whether it was written, by the end of the update.
    virtual void rasterize(
        const ContentHandle &content,
        const SurfaceRef &target,
        const Rect &targetRect,
        const std::optional<Rect> &region,
        std::function<void(bool)> completion
    ) = 0;
    /// A content surface Core no longer holds; the backend keeps it until the frames reading it end.
    virtual void retireSurface(const SurfaceRef &surface) = 0;
    /// `IPR_ATLAS_TRACE`: a shared slot re-rasterized, and why.
    virtual void traceAtlasRefresh(const ContentHandle &content, const AtlasSlot &slot, const AtlasSlotRequest &request, bool invalidated, bool scaleChanged) = 0;
};

using ContentAtlasState = AtlasState<ContentHandle>;

/// The contents' storage: the atlases of each kind, which contents need rasterizing, and what
/// each content is drawn from this frame.
class ContentAtlases {
public:
    /// The atlas of each kind.
    const ContentAtlasState &atlas(AtlasKind kind) const { return atlases_[static_cast<int>(kind)]; }
    const ContentAtlasState *atlases() const { return atlases_; }
    /// Forgets every atlas and dedicated slot.
    void clear();

    // MARK: Invalidation

    /// `content` needs rasterizing again.
    void noteDirty(const ContentHandle &content) { pendingDirty_.insert(content); }
    /// Forgets every pending invalidation.
    void clearDirty() { pendingDirty_.clear(); }
    /// Starts a frame: the pending invalidations become the frame's.
    void beginFrameDirty() {
        frameDirty_.clear();
        frameDirty_.swap(pendingDirty_);
    }
    /// The frame was not submitted: its invalidations are pending again.
    void restoreFrameDirty() {
        pendingDirty_.merge(frameDirty_);
        frameDirty_.clear();
    }

    // MARK: The frame's contents

    /// Starts a frame's content state: nothing prepared, filled, standalone, admitted or drawn.
    void beginFrame();
    /// The contents drawn from rasters this frame, in preparation order (repeats possible).
    std::vector<ContentHandle> &frameContents() { return frameContents_; }
    /// The contents drawn from solid fills, with their premultiplied colors.
    std::unordered_map<ContentHandle, std::array<double, 4>> &solidFills() { return solidFills_; }
    /// The layers drawn from standalone surfaces this frame.
    std::unordered_map<std::shared_ptr<Layer>, SurfaceRef> &standaloneSurfaces() { return standaloneSurfaces_; }
    /// The contents the atlases admit this frame.
    std::unordered_set<ContentHandle> &atlasContents() { return atlasContents_; }
    /// The raster region each content rendered by region is drawn by this frame.
    std::unordered_map<ContentHandle, Rect> &contentRegions() { return contentRegions_; }
    /// Drops the frame's standalone surfaces (no frame record keeps a source alive between frames).
    void endFrame() { standaloneSurfaces_.clear(); }

    /// Brings the atlases up to date for the frame at `renderScale`, rasterizing dirty contents
    /// (`updateAtlasesWithDirtyContents`): each prepared content takes a shared slot when the
    /// atlas admits it, a dedicated window when it renders by region, else a dedicated slot; a
    /// content not drawn keeps its slot; shared atlases are placed, grown or repacked, and slots
    /// refreshed on invalidation or a scale change; contents beyond the texture limit are reported.
    void update(double renderScale, double maximumTextureDimension, FrameMetrics *metrics, ContentBackend &backend);

private:
    std::vector<size_t> placeAtlasContents(
        ContentAtlasState *atlas,
        AtlasKind kind,
        const std::vector<ContentHandle> &contents,
        const std::vector<AtlasSlotRequest> &requests,
        double maximumTextureDimension,
        FrameMetrics *metrics,
        ContentBackend &backend
    );
    size_t updateDedicatedSlots(
        ContentAtlasState *atlas,
        AtlasKind kind,
        const std::vector<ContentHandle> &contents,
        const std::vector<DedicatedAtlasRequest> &requests,
        bool scaleChanged,
        double maximumTextureDimension,
        AtlasSlotRequest *largestFailure,
        FrameMetrics *metrics,
        ContentBackend &backend
    );
    void renderAtlasItems(const std::vector<size_t> &itemIndices, ContentAtlasState *atlas, FrameMetrics *metrics, ContentBackend &backend);

    ContentAtlasState atlases_[kAtlasKindCount]{};
    std::unordered_set<ContentHandle> pendingDirty_;
    std::unordered_set<ContentHandle> frameDirty_;
    std::vector<ContentHandle> frameContents_;
    std::unordered_map<ContentHandle, std::array<double, 4>> solidFills_;
    std::unordered_map<std::shared_ptr<Layer>, SurfaceRef> standaloneSurfaces_;
    std::unordered_set<ContentHandle> atlasContents_;
    std::unordered_map<ContentHandle, Rect> contentRegions_;
    double lastRenderScale_ = 0;
    DiagnosticGate atlasGate_;
    DiagnosticGate atlasAllocationGates_[kAtlasKindCount];
    DiagnosticGate dedicatedAllocationGate_;
    DiagnosticGate contentLimitGate_;
};

} // namespace ipr::rendering
