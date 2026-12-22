//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Atlas placement, slot allocation, and rasterization policy. The backend executes through
// `ContentBackend` in the order these functions invoke it.

#include "Rendering/ContentAtlases.h"
#include "Rendering/ContentRegion.h"
#include "Rendering/FrameMetrics.h"
#include "Rendering/RasterGeometry.h"
#include "Rendering/RectGeometry.h"
#include <algorithm>
#include <climits>
#include <cmath>

namespace ipr::rendering {

void ContentAtlases::clear() {
    for (auto &atlas : atlases_) {
        atlas.clear();
    }
}

void ContentAtlases::beginFrame() {
    frameContents_.clear();
    solidFills_.clear();
    standaloneSurfaces_.clear();
    atlasContents_.clear();
    contentRegions_.clear();
}

void ContentAtlases::update(double renderScale, double maximumTextureDimension, FrameMetrics *metrics, ContentBackend &backend) {
    const bool scaleChanged = lastRenderScale_ != renderScale;
    lastRenderScale_ = renderScale;
    const int sharedMaxDimension = std::min(kSharedAtlasMaxDimension, static_cast<int>(maximumTextureDimension));

    std::vector<ContentHandle> contents[kAtlasKindCount];
    std::vector<AtlasSlotRequest> requests[kAtlasKindCount];
    std::vector<ContentHandle> dedicatedContents[kAtlasKindCount];
    std::vector<DedicatedAtlasRequest> dedicatedRequests[kAtlasKindCount];
    std::unordered_set<ContentHandle> seen;
    std::unordered_set<ContentHandle> standaloneContents;
    for (const auto &[layer, surface] : standaloneSurfaces_) {
        standaloneContents.insert(backend.contentForLayer(layer));
    }
    size_t beyondLimit = 0;
    Size largestBeyondLimit{0, 0};
    for (const ContentHandle &content : frameContents_) {
        if (!seen.insert(content).second) {
            continue;
        }
        if (!atlasContents_.count(content)) {
            if (standaloneContents.count(content)) {
                continue;
            }
            // Visibility does not evict an existing slot. Keep its stored extent without
            // preparing content or allocating a slot for a content that has never been drawn.
            for (int index = 0; index < kAtlasKindCount; ++index) {
                const auto &atlas = atlases_[index];
                if (const auto found = atlas.indices.find(content); found != atlas.indices.end()) {
                    const auto &slot = atlas.slots[found->second];
                    if (atlas.surface && slot.rect.size.width > 0 && slot.rect.size.height > 0) {
                        contents[index].push_back(content);
                        requests[index].push_back({slot.width, slot.height, slot.contentSize, slot.encoding});
                    }
                }
                if (const auto found = atlas.dedicated.find(content); found != atlas.dedicated.end()) {
                    const auto &slot = found->second.slot;
                    dedicatedContents[index].push_back(content);
                    dedicatedRequests[index].push_back(
                        {{slot.width, slot.height, slot.contentSize, slot.encoding}, std::nullopt, true}
                    );
                }
            }
            continue;
        }
        const Size contentSize = backend.preparedRasterSize(content, renderScale);
        const AtlasKind kind = atlasKindForContent(backend.requiresHighPrecisionTexture(content));
        const int index = static_cast<int>(kind);
        const ContentEncoding encoding = colorEncoding();
        // A content that renders by region holds only what its draws read once it is too large for
        // the shared atlas, up to any size its window fits the texture limit for.
        const bool renderedByRegion = backend.rendersRegions(content);
        const Rect extent = contentRasterExtent({contentSize.width, contentSize.height});
        const bool representable = extent.size.width >= 1 && extent.size.height >= 1 &&
            extent.size.width <= INT_MAX / 2 && extent.size.height <= INT_MAX / 2;
        const int slotWidth = slotDimension(contentSize.width, maximumTextureDimension);
        const int slotHeight = slotDimension(contentSize.height, maximumTextureDimension);
        if (slotWidth != 0 && slotHeight != 0 && atlasAdmitsSlot(slotWidth, slotHeight, sharedMaxDimension)) {
            contents[index].push_back(content);
            requests[index].push_back({slotWidth, slotHeight, {contentSize.width, contentSize.height}, encoding});
            continue;
        }
        if (renderedByRegion && representable) {
            DedicatedAtlasRequest request{{static_cast<int>(extent.size.width), static_cast<int>(extent.size.height), {contentSize.width, contentSize.height}, encoding}};
            const auto region = contentRegions_.find(content);
            if (region == contentRegions_.end()) {
                request.undrawn = true;
            } else {
                request.region = region->second;
            }
            dedicatedContents[index].push_back(content);
            dedicatedRequests[index].push_back(request);
            continue;
        }
        if (slotWidth != 0 && slotHeight != 0) {
            dedicatedContents[index].push_back(content);
            dedicatedRequests[index].push_back({{slotWidth, slotHeight, {contentSize.width, contentSize.height}, encoding}});
            continue;
        }
        if (std::ceil(contentSize.width) > maximumTextureDimension || std::ceil(contentSize.height) > maximumTextureDimension) {
            ++beyondLimit;
            if (!(contentSize.width * contentSize.height <= largestBeyondLimit.width * largestBeyondLimit.height)) {
                largestBeyondLimit = contentSize;
            }
        }
    }
    if (beyondLimit > 0) {
        contentLimitGate_.report(DiagnosticLevel::Error, "Renderer", diagnostics::message(
            beyondLimit, " content raster(s) exceed the ", (unsigned long)maximumTextureDimension, " px texture limit and are not drawn; the largest is ",
            (long long)std::min(std::ceil(largestBeyondLimit.width), 1e15), "x", (long long)std::min(std::ceil(largestBeyondLimit.height), 1e15), " px"
        ));
    } else {
        contentLimitGate_.reset();
    }

    size_t dedicatedFailures = 0;
    AtlasSlotRequest largestFailure;
    // The frame's rasterizations share one staging texture per format, one compute encoder and
    // one copy encoder, encoded after every placement's
    // clears and copies.
    backend.beginAtlasUpdate();
    for (int index = 0; index < kAtlasKindCount; ++index) {
        ContentAtlasState *atlas = &atlases_[index];
        const auto &kindContents = contents[index];
        const auto &kindRequests = requests[index];
        auto &ownContents = dedicatedContents[index];
        auto &ownRequests = dedicatedRequests[index];
        if (kindRequests.empty()) {
            if (atlas->surface) {
                backend.retireSurface(atlas->surface);
            }
            atlas->clearShared();
        } else {
            std::vector<const AtlasSlot *> held(kindRequests.size(), nullptr);
            for (size_t request = 0; request < kindRequests.size(); ++request) {
                const auto it = atlas->indices.find(kindContents[request]);
                held[request] = it == atlas->indices.end() ? nullptr : &atlas->slots[it->second];
            }
            std::vector<size_t> rendered;
            if (!atlas->surface || atlasNeedsRebuild(atlas->slots.size(), kindRequests,
                [&](size_t request) { return held[request]; })) {
                rendered = placeAtlasContents(atlas, static_cast<AtlasKind>(index), kindContents, kindRequests, maximumTextureDimension, metrics, backend);
            }

            std::vector<size_t> toReplace;
            for (size_t request = 0; request < kindRequests.size(); ++request) {
                const size_t slotIndex = atlas->indices.at(kindContents[request]);
                AtlasSlot &slot = atlas->slots[slotIndex];
                if (!atlasContents_.count(kindContents[request])) {
                    if (frameDirty_.count(kindContents[request]) ||
                        (scaleChanged && !backend.isImageContent(kindContents[request]))) {
                        slot.valid = false;
                    }
                    continue;
                }
                if (!atlas->surface || slot.rect.size.width <= 0 || slot.rect.size.height <= 0) {
                    // The shared texture holds no rect for it: it takes a dedicated slot.
                    ownContents.push_back(kindContents[request]);
                    ownRequests.push_back({kindRequests[request]});
                    continue;
                }
                if (std::find(rendered.begin(), rendered.end(), request) != rendered.end()) {
                    continue;
                }
                const bool invalidated = frameDirty_.count(kindContents[request]) > 0;
                const bool rasterChangedWithScale = scaleChanged && !backend.isImageContent(kindContents[request]);
                if (slotNeedsRefresh(slot, kindRequests[request], invalidated, rasterChangedWithScale)) {
                    backend.traceAtlasRefresh(kindContents[request], slot, kindRequests[request], invalidated, rasterChangedWithScale);
                    slot.contentSize = kindRequests[request].contentSize;
                    slot.encoding = kindRequests[request].encoding;
                    toReplace.push_back(slotIndex);
                }
            }
            if (!toReplace.empty()) {
                renderAtlasItems(toReplace, atlas, metrics, backend);
            }
        }
        dedicatedFailures += updateDedicatedSlots(atlas, static_cast<AtlasKind>(index), ownContents, ownRequests, scaleChanged,
            maximumTextureDimension, &largestFailure, metrics, backend);
    }
    backend.endAtlasUpdate();
    if (dedicatedFailures > 0) {
        dedicatedAllocationGate_.report(DiagnosticLevel::Error, "Renderer", diagnostics::message(
            "could not allocate dedicated textures for ", dedicatedFailures, " content(s), which are not drawn; the largest is ",
            largestFailure.width, "x", largestFailure.height, " px"
        ));
    } else {
        dedicatedAllocationGate_.reset();
    }
}

std::vector<size_t> ContentAtlases::placeAtlasContents(
    ContentAtlasState *atlas,
    AtlasKind kind,
    const std::vector<ContentHandle> &contents,
    const std::vector<AtlasSlotRequest> &requests,
    double maximumTextureDimension,
    FrameMetrics *metrics,
    ContentBackend &backend
) {
    const int currentSize = atlas->surface ? static_cast<int>(atlas->surface->description().allocatedWidth) : 0;
    const int sharedMaxDimension = std::min(kSharedAtlasMaxDimension, static_cast<int>(maximumTextureDimension));
    std::vector<const AtlasSlot *> held(requests.size(), nullptr);
    // Copies of the held slots, restored when the texture this placement needs cannot be allocated.
    std::vector<std::optional<AtlasSlot>> previousSlots(requests.size());
    for (size_t index = 0; index < requests.size(); ++index) {
        const auto it = atlas->indices.find(contents[index]);
        if (it != atlas->indices.end()) {
            held[index] = &atlas->slots[it->second];
            previousSlots[index] = atlas->slots[it->second];
        }
    }
    const auto placement = placeAtlasSlots(currentSize, requests, held, sharedMaxDimension);
    for (const size_t skipped : placement.skipped) {
        atlasGate_.report(DiagnosticLevel::Error, "Renderer", diagnostics::message("content slot ", requests[skipped].width, "x", requests[skipped].height, " is too large; skipped"));
    }

    // The new slot table, in request order: a kept slot carries its rect, validity and extent; a
    // placed slot starts invalid until it is rendered; an unplaced slot has no rect.
    std::vector<AtlasSlot> slots;
    slots.reserve(requests.size());
    std::vector<bool> placed(requests.size(), false);
    for (const size_t index : placement.placed) {
        placed[index] = true;
    }
    for (size_t index = 0; index < requests.size(); ++index) {
        if (held[index] && !placed[index] && !placement.repacked) {
            slots.push_back(*held[index]);
        } else {
            slots.push_back({requests[index].width, requests[index].height, requests[index].contentSize,
                placement.rects[index], false, requests[index].encoding});
        }
    }
    const SurfaceRef previous = atlas->surface;
    atlas->clearShared();
    atlas->contents = contents;
    atlas->slots = std::move(slots);
    for (size_t index = 0; index < contents.size(); ++index) {
        atlas->indices[contents[index]] = index;
    }
    if (placement.size == 0) {
        // Nothing is placed in a shared texture; every request takes a dedicated slot.
        if (previous) {
            backend.retireSurface(previous);
        }
        return {};
    }

    if (previous && placement.size == currentSize && !placement.repacked) {
        // Placed in the free space of the same texture: clear reused rects unless the content's
        // immediate rasterization writes every texel of its slot, as in a fresh atlas.
        atlas->surface = previous;
        std::vector<Rect> rects;
        rects.reserve(placement.placed.size());
        for (const size_t index : placement.placed) {
            const auto &content = contents[index];
            if (!atlasContents_.count(content) || !backend.overwritesFullAtlasSlot(content)) {
                rects.push_back(placement.rects[index]);
            }
        }
        if (!rects.empty()) {
            backend.clearRects(previous, rects);
        }
    } else {
        // Atlases live across frames, so they are allocated directly and never through the frame pool.
        const SurfaceRef atlasSurface = backend.allocateContentSurface(kind, (size_t)placement.size, (size_t)placement.size);
        if (!atlasSurface) {
            // The previous texture keeps the slots it holds valid; every other request takes a
            // dedicated slot, so a failed allocation never removes content that was drawn.
            size_t moved = 0;
            for (size_t index = 0; index < requests.size(); ++index) {
                AtlasSlot &slot = atlas->slots[index];
                const auto &old = previousSlots[index];
                if (previous && old && old->valid && old->width == requests[index].width && old->height == requests[index].height) {
                    slot = *old;
                } else {
                    slot.rect = {};
                    slot.valid = false;
                    ++moved;
                }
            }
            atlas->surface = previous;
            atlasAllocationGates_[static_cast<int>(kind)].report(DiagnosticLevel::Error, "Renderer", diagnostics::message(
                "could not allocate a ", placement.size, " px content atlas; kept the previous ", currentSize, " px atlas, ", moved, " content(s) use dedicated textures"
            ));
            return {};
        }
        atlasAllocationGates_[static_cast<int>(kind)].reset();
        if (previous) {
            backend.retireSurface(previous);
        }
        atlas->surface = atlasSurface;
        if (placement.repacked && metrics) {
            metrics->atlasRebuilds += 1;
        }
        if (previous && !placement.repacked) {
            // Grown: kept slots keep their coordinates, so the previous atlas is copied to the origin.
            backend.copyContentSurface(previous, atlasSurface);
        }
    }
    renderAtlasItems(placement.placed, atlas, metrics, backend);
    return placement.placed;
}

size_t ContentAtlases::updateDedicatedSlots(
    ContentAtlasState *atlas,
    AtlasKind kind,
    const std::vector<ContentHandle> &contents,
    const std::vector<DedicatedAtlasRequest> &requests,
    bool scaleChanged,
    double maximumTextureDimension,
    AtlasSlotRequest *largestFailure,
    FrameMetrics *metrics,
    ContentBackend &backend
) {
    std::unordered_map<ContentHandle, DedicatedAtlasSlot> dedicated;
    size_t failed = 0;
    for (size_t index = 0; index < contents.size(); ++index) {
        const auto &content = contents[index];
        const auto &request = requests[index].slot;
        const auto &region = requests[index].region;
        const auto found = atlas->dedicated.find(content);
        // The same raster: its size is unchanged, so a held window still maps the same pixels.
        const bool held = found != atlas->dedicated.end() && found->second.slot.width == request.width && found->second.slot.height == request.height;
        const bool invalidated = frameDirty_.count(content) > 0;
        const bool rasterChangedWithScale = scaleChanged && !backend.isImageContent(content);
        const bool stale = !held || slotNeedsRefresh(found->second.slot, request, invalidated, rasterChangedWithScale);
        if (requests[index].undrawn) {
            // Kept for a later draw only while it still holds the current raster.
            if (!stale) {
                dedicated[content] = found->second;
            }
            continue;
        }
        const Rect extent{0, 0, static_cast<double>(request.width), static_cast<double>(request.height)};
        Rect window = extent;
        if (region) {
            window = held && windowServes(found->second.window, *region, request.contentSize)
                ? found->second.window
                : contentWindow(*region, request.contentSize, maximumTextureDimension);
        }
        const size_t width = static_cast<size_t>(window.size.width);
        const size_t height = static_cast<size_t>(window.size.height);
        // A moved window of an unchanged raster keeps the pixels both windows hold and renders only
        // the bands it adds.
        std::optional<Rect> kept;
        if (region && held && !stale && found->second.slot.valid && !(found->second.window == window)) {
            kept = intersection(found->second.window, window);
        }
        DedicatedAtlasSlot entry;
        bool render = true;
        if (held && found->second.surface->description().allocatedWidth == width && found->second.surface->description().allocatedHeight == height) {
            entry = found->second;
            render = stale || !(entry.window == window);
            if (kept && !backend.moveWindowPixels(entry.surface, entry.surface, found->second.window, window, *kept)) {
                kept.reset();
            }
        } else {
            const SurfaceRef slotSurface = backend.allocateContentSurface(kind, width, height);
            if (!slotSurface) {
                // Not drawn this frame; the allocation is attempted again on the next one.
                ++failed;
                if ((int64_t)width * (int64_t)height > (int64_t)largestFailure->width * largestFailure->height) {
                    *largestFailure = {static_cast<int>(width), static_cast<int>(height), request.contentSize, request.encoding};
                }
                continue;
            }
            entry.surface = slotSurface;
            if (kept && !backend.moveWindowPixels(found->second.surface, slotSurface, found->second.window, window, *kept)) {
                kept.reset();
            }
        }
        entry.window = window;
        entry.slot.width = request.width;
        entry.slot.height = request.height;
        entry.slot.rect = {0, 0, window.size.width, window.size.height};
        if (render && kept) {
            entry.slot.contentSize = request.contentSize;
            entry.slot.encoding = request.encoding;
            entry.slot.valid = true;
            for (const Rect &band : windowBands(window, *kept)) {
                if (metrics) {
                    metrics->atlasRasterAttempts += 1;
                    metrics->atlasRasterPixels += (uint64_t)band.size.width * (uint64_t)band.size.height;
                }
                const Rect target{band.origin.x - window.origin.x, band.origin.y - window.origin.y, band.size.width, band.size.height};
                // The slot holds the raster once every band is written.
                backend.rasterize(content, entry.surface, target, band, [this, atlas, content](bool rasterized) {
                    const auto stored = atlas->dedicated.find(content);
                    if (stored != atlas->dedicated.end()) {
                        stored->second.slot.valid = rasterized && stored->second.slot.valid;
                    }
                    if (!rasterized) {
                        pendingDirty_.insert(content);
                    }
                });
            }
        } else if (render) {
            entry.slot.contentSize = request.contentSize;
            entry.slot.encoding = request.encoding;
            if (metrics) {
                metrics->atlasRasterAttempts += 1;
                metrics->atlasRasterPixels += (uint64_t)width * (uint64_t)height;
            }
            const Rect target{0, 0, static_cast<double>(width), static_cast<double>(height)};
            entry.slot.valid = false;
            backend.rasterize(content, entry.surface, target, region ? std::optional<Rect>(window) : std::nullopt,
                [this, atlas, content](bool rasterized) {
                    const auto stored = atlas->dedicated.find(content);
                    if (stored != atlas->dedicated.end()) {
                        stored->second.slot.valid = rasterized;
                    }
                    if (!rasterized) {
                        pendingDirty_.insert(content);
                    }
                });
        }
        dedicated[content] = entry;
    }
    for (const auto &[content, entry] : atlas->dedicated) {
        const auto kept = dedicated.find(content);
        if (kept == dedicated.end() || kept->second.surface->backendObject() != entry.surface->backendObject()) {
            backend.retireSurface(entry.surface);
        }
    }
    atlas->dedicated = std::move(dedicated);
    return failed;
}

void ContentAtlases::renderAtlasItems(const std::vector<size_t> &itemIndices, ContentAtlasState *atlas, FrameMetrics *metrics, ContentBackend &backend) {
    if (!atlas->surface || itemIndices.empty()) {
        return;
    }
    // Contents reach this point through `Layer::didChange(Content)`, which already moved the raster
    // revision of every layer above them, or through the renderer's content invalidation, which
    // does the same; a render-scale change is part of the cache key. Cached rasters of unrelated
    // subtrees stay valid.
    for (const size_t itemIndex : itemIndices) {
        AtlasSlot &slot = atlas->slots[itemIndex];
        const auto &content = atlas->contents[itemIndex];
        if (!atlasContents_.count(content)) {
            // Repacking can move a retained, invisible slot. Refill it only when it is used.
            slot.valid = false;
            continue;
        }
        if (metrics) {
            metrics->atlasRasterAttempts += 1;
            metrics->atlasRasterPixels += (uint64_t)slot.width * (uint64_t)slot.height;
        }
        slot.valid = false;
        backend.rasterize(content, atlas->surface, slot.rect, std::nullopt, [this, atlas, itemIndex, content](bool rasterized) {
            atlas->slots[itemIndex].valid = rasterized;
            if (!rasterized) {
                // Keep the pending invalidation so the content is retried on the next requested frame.
                pendingDirty_.insert(content);
            }
        });
    }
}

} // namespace ipr::rendering
