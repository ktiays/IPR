//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/ContentEncoding.h"
#include "Rendering/SurfaceRegistry.h"
#include "Scene/Layer.h"
#include <optional>
#include <unordered_map>
#include <vector>

namespace ipr::rendering {

/// Atlases are keyed by what they store and at which precision.
enum class AtlasKind : int {
    /// Premultiplied color, 8 bits per channel.
    ColorLow = 0,
    /// Premultiplied color, 16 bits per channel (`requiresHighPrecisionTexture`).
    ColorHigh = 1,
    /// Signed color intermediates, including displacement vectors, in float16 storage.
    ColorFloat16 = 2,
};
constexpr int kAtlasKindCount = 3;

/// The atlas a content belongs to, by its color precision.
AtlasKind atlasKindForContent(bool highPrecisionColor);

/// Integer slot dimension for a fractional pixel extent; 0 when it is not representable within
/// `maxDimension`.
int slotDimension(double extent, double maxDimension);
int nextPowerOfTwo(int value);

/// The side a shared atlas grows to at most: 64 MB of 8-bit color, 128 MB at 16 bits. Contents it
/// cannot hold take a dedicated texture of their own slot size instead of growing it further.
inline constexpr int kSharedAtlasMaxDimension = 4096;

/// True when a slot is packed into the shared atlas of side at most `sharedMaxDimension`: neither
/// side exceeds half of it, so one content never takes more than a quarter of that atlas. Larger
/// contents take a dedicated texture so they do not grow the shared atlas.
bool atlasAdmitsSlot(int width, int height, int sharedMaxDimension);

/// What a content asks of its atlas this frame.
struct AtlasSlotRequest {
    int width = 0;
    int height = 0;
    /// The source raster extent at the slot's top-left; independent of logical placement.
    Size contentSize;
    ContentEncoding encoding = colorEncoding();
};

/// A slot held in an atlas.
struct AtlasSlot {
    int width = 0;
    int height = 0;
    Size contentSize;
    /// Placement in atlas pixels.
    Rect rect;
    /// False when the content could not be produced; the slot is then never drawn.
    bool valid = false;
    ContentEncoding encoding = colorEncoding();
};

/// True when the set of contents or a slot size changed: the atlas is packed again. `existing(i)`
/// returns the slot currently held by the content of request `i`, or null.
template <class Existing>
bool atlasNeedsRebuild(size_t heldSlots, const std::vector<AtlasSlotRequest> &requests, Existing existing) {
    if (heldSlots != requests.size()) {
        return true;
    }
    for (size_t index = 0; index < requests.size(); ++index) {
        const AtlasSlot *slot = existing(index);
        if (!slot || slot->width != requests[index].width || slot->height != requests[index].height) {
            return true;
        }
    }
    return false;
}

/// True when a kept slot must be rendered again: the content was invalidated, its extent or
/// encoding changed, its raster depends on a render scale that changed, or it never succeeded.
bool slotNeedsRefresh(const AtlasSlot &slot, const AtlasSlotRequest &request, bool invalidated, bool rasterChangedWithScale);

/// The packing of one atlas.
struct AtlasLayout {
    /// The square side in pixels; 0 when nothing was packed.
    int size = 0;
    /// True when every packable request was placed.
    bool fits = false;
    /// Requests whose slot area overflows; they are not placed.
    std::vector<size_t> skipped;
    /// Packable requests that did not fit into a `maxDimension` square; they are not placed.
    std::vector<size_t> unplaced;
    /// Placement order (largest area first); the indices of `rects` that are set.
    std::vector<size_t> order;
    /// One rect per request, in atlas pixels; zero for skipped and unplaced requests.
    std::vector<Rect> rects;
};

/// Packs `requests` into the smallest power-of-two square up to `maxDimension`. When no square up
/// to it holds them all, the `maxDimension` square takes what fits, largest area first, and the
/// rest are unplaced.
AtlasLayout packAtlas(const std::vector<AtlasSlotRequest> &requests, int maxDimension);

/// Where this frame's requests live in an atlas that already holds slots.
struct AtlasPlacement {
    /// The square side in pixels; 0 when nothing was placed.
    int size = 0;
    /// True when every packable request has a rect.
    bool fits = false;
    /// True when every slot was packed again: nothing of the previous atlas is kept.
    bool repacked = false;
    /// Requests whose slot area overflows; they are not placed.
    std::vector<size_t> skipped;
    /// Packable requests that did not fit into a `maxDimension` square; they are not placed.
    std::vector<size_t> unplaced;
    /// One rect per request, in atlas pixels; zero for skipped and unplaced requests.
    std::vector<Rect> rects;
    /// Requests at a new position, largest area first; only these must be rendered because of
    /// the placement. A kept slot has the rect and pixels it held before.
    std::vector<size_t> placed;
};

/// Places `requests` into an atlas of side `currentSize` (0 when there is none). `held[i]` is the
/// slot request `i`'s content holds, or null. A held slot of the requested size keeps its rect;
/// every other request is placed in the space the kept slots leave free. When they do not fit, the
/// atlas doubles (kept slots keep their coordinates) up to `maxDimension`; when growth cannot hold
/// them, or when every request would fit in a square a quarter of the current side, all requests
/// are packed again as by `packAtlas`, which leaves the ones that do not fit unplaced.
AtlasPlacement placeAtlasSlots(
    int currentSize,
    const std::vector<AtlasSlotRequest> &requests,
    const std::vector<const AtlasSlot *> &held,
    int maxDimension
);

/// The extent of one staging texture of a frame's atlas updates.
struct StagingPage {
    int width = 0;
    int height = 0;
};

/// Where a frame's rasters are written before they are copied into their slots.
struct StagingLayout {
    std::vector<StagingPage> pages;
    /// One per request: its page and its rect on that page.
    std::vector<size_t> pageOfRequest;
    std::vector<Rect> rects;
};

/// Places rasters of the given sizes (each side from 1 to `maxDimension`) in shelves: tallest first,
/// left to right, a new shelf below when a row is full and a new page when a page would exceed
/// `maxDimension`. The pages share one width, the widest raster or the side of a square of the
/// total area, whichever is larger, up to `maxDimension`. The rects of a page are disjoint and lie
/// inside it.
StagingLayout layoutStagingRegions(const std::vector<Size> &sizes, int maxDimension);

/// A content drawn from a surface of its own; the slot rect is at the surface's origin.
struct DedicatedAtlasSlot {
    /// The whole raster's slot: `width`, `height` and `contentSize` describe the raster, `rect`
    /// the texels the surface holds.
    AtlasSlot slot;
    SurfaceRef surface;
    /// The raster pixels the surface holds: the whole extent, or the window of a content
    /// rendered by region.
    Rect window;
};

/// What a dedicated slot holds this frame.
struct DedicatedAtlasRequest {
    AtlasSlotRequest slot;
    /// The raster pixels this frame's draws read, for a content rendered by region; none renders
    /// the whole raster.
    std::optional<Rect> region;
    /// No draw reads the content this frame: a valid slot is kept as it is and none is created.
    bool undrawn = false;
};

/// One atlas kind's state: the shared surface and the slots it holds, indexed by content, and the
/// contents drawn from dedicated surfaces. `Content` is the backend's handle of a content (its
/// rasterizer), an equality key Core never interprets.
template <typename Content>
struct AtlasState {
    std::unordered_map<Content, size_t> indices;
    std::vector<Content> contents;
    std::vector<AtlasSlot> slots;
    SurfaceRef surface;
    /// Contents of this kind the shared surface does not hold: not admitted to it, not fitting
    /// within its limit, or placed while its surface could not be allocated.
    std::unordered_map<Content, DedicatedAtlasSlot> dedicated;

    /// Forgets the shared surface and its slots; dedicated slots are kept.
    void clearShared() {
        indices.clear();
        contents.clear();
        slots.clear();
        surface = nullptr;
    }

    void clear() {
        clearShared();
        dedicated.clear();
    }
};

} // namespace ipr::rendering
