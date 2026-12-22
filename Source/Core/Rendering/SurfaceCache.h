//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SurfaceRegistry.h"
#include "Rendering/Projection.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <list>
#include <memory>
#include <vector>

namespace ipr::rendering {

struct PixelBounds {
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;

    static PixelBounds infinite() {
        constexpr int32_t half = std::numeric_limits<int32_t>::max() / 2;
        return {-half, -half, std::numeric_limits<int32_t>::max(), std::numeric_limits<int32_t>::max()};
    }

    static constexpr int32_t kMaxFiniteExtent = (1 << 30) - 2;

    /// Whether both dimensions are at least one and below the infinite extent sentinel.
    bool isFiniteAndNonEmpty() const {
        return std::max(width, height) <= kMaxFiniteExtent && std::min(width, height) >= 1;
    }

    PixelBounds grownByAPixel() const {
        if (!isFiniteAndNonEmpty()) {
            return *this;
        }
        PixelBounds grown{x - 1, y - 1, width + 2, height + 2};
        if (grown.width < 1 || grown.height < 1) {
            grown.width = 0;
            grown.height = 0;
        }
        return grown;
    }

    bool operator==(const PixelBounds &) const = default;
};

inline Point transformTranslation(const ProjectionMatrix &transform) {
    return {transform[6], transform[7]};
}

inline bool onlyTranslate(const ProjectionMatrix &a, const ProjectionMatrix &b) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3] && a[4] == b[4] && a[5] == b[5] && a[8] == b[8];
}

/// A surface a `SurfaceCache` keeps: the backend's resource behind it, its bounds in the pixels of
/// the space it is used in, and the offset of its origin from the position it moves with.
class CachedSurface {
public:
    virtual ~CachedSurface() = default;

    /// Where the surface lies now and its allocated size.
    PixelBounds bounds;
    /// The origin minus the position it was drawn at, so that a reuse at a new position places it there.
    int32_t offsetX = 0;
    int32_t offsetY = 0;
    /// Allocated bytes: width × height × bytes per pixel of the allocation.
    uint64_t bytes = 0;
    /// The surface the backend drew, owned by the cache outside the frame's pool.
    SurfaceRef surface;
};

class SurfaceCache {
public:
    struct Item {
        uint32_t id = 0;
        uint32_t version = 0;
        /// The update seed of the last fetch.
        uint32_t stamp = 0;
        /// The update seed in which `surface` was stored or last returned by `cacheGetSurface`.
        uint32_t surfaceStamp = 0;
        /// The region drawn into the surface relative to the stored transform's translation.
        PixelBounds region = PixelBounds::infinite();
        /// The transform the surface was drawn under.
        ProjectionMatrix transform{1, 0, 0, 0, 1, 0, 0, 0, 1};
        std::shared_ptr<CachedSurface> surface;
    };

    /// Maximum byte budget for retained cached surfaces.
    void setBudget(uint64_t bytes) { budget_ = bytes; }
    uint64_t budget() const { return budget_; }
    uint64_t bytes() const { return bytes_; }
    size_t itemCount() const { return items_.size(); }
    /// Monotonic update seed stamped onto fetched cache items.
    void setUpdateSeed(uint32_t seed) { seed_ = seed; }
    /// Whether stores keep their surface.
    void setStoresSurfaces(bool stores) { storesSurfaces_ = stores; }
    /// Invoked when an evicted or replaced surface from a prior update is no longer held by any item.
    void setReleaseCallback(std::function<void(const SurfaceRef &)> callback) { releaseCallback_ = std::move(callback); }
    /// Misses of `cacheGetSurface`.
    uint64_t misses() const { return misses_; }

    /// Fetches or inserts the item for `id` at the most recent end; a different version drops its
    /// surface and its region. The item becomes the most recent and is stamped with the update's
    /// seed. Returns null for id 0.
    Item *cacheFetch(uint32_t id, uint32_t version) {
        if (id == 0) {
            return nullptr;
        }
        auto found = items_.begin();
        for (; found != items_.end(); ++found) {
            if (found->id == id) {
                break;
            }
        }
        if (found != items_.end()) {
            if (found->version != version) {
                cacheSetSurface(*found, nullptr);
                found->region = PixelBounds::infinite();
                found->version = version;
            }
            items_.splice(items_.end(), items_, found);
        } else {
            Item item;
            item.id = id;
            item.version = version;
            items_.push_back(std::move(item));
        }
        Item &item = items_.back();
        item.stamp = seed_;
        return &item;
    }

    /// Returns the item's origin-relative surface when `transform` is only a translation of the
    /// one it was drawn under and `request` (in the space `transform` maps to) lies inside its
    /// region grown by a pixel; otherwise the surface is dropped.
    std::shared_ptr<CachedSurface> cacheGetSurface(Item &item, PixelBounds request, const ProjectionMatrix &transform) {
        if (!item.surface) {
            misses_ += 1;
            return nullptr;
        }
        if (!onlyTranslate(item.transform, transform)) {
            cacheSetSurface(item, nullptr);
            item.region = {};
        }
        const Point translation = transformTranslation(transform);
        request.x = (int32_t)((double)request.x - translation.x);
        request.y = (int32_t)((double)request.y - translation.y);
        const PixelBounds stored = item.region.grownByAPixel();
        const bool empty = stored.width <= 0 || stored.height <= 0 || request.width < 0 || request.height < 0;
        if (empty || stored.x > request.x || stored.y > request.y || request.x + request.width > stored.x + stored.width ||
            request.y + request.height > stored.y + stored.height) {
            cacheSetSurface(item, nullptr);
            item.region = {};
        }
        if (!item.surface) {
            misses_ += 1;
        } else {
            item.surfaceStamp = seed_;
        }
        return item.surface;
    }

    /// Replaces the item's surface. Over budget, items from the least recent end that hold a
    /// surface are freed until the new one fits, stopping at an item fetched in this update or at
    /// the item itself; a surface that still does not fit is not stored.
    void cacheSetSurface(Item &item, std::shared_ptr<CachedSurface> surface) {
        if (item.surface == surface) {
            return;
        }
        if (item.surface) {
            bytes_ -= item.surface->bytes;
            SurfaceRef dropped = item.surface->surface;
            const uint32_t droppedStamp = item.surfaceStamp;
            item.surface.reset();
            item.surfaceStamp = 0;
            releaseSurfaceIfUnused(std::move(dropped), droppedStamp, &item);
        }
        if (!surface || !storesSurfaces_) {
            return;
        }
        const uint64_t needed = surface->bytes;
        if (bytes_ + needed > budget_) {
            for (auto it = items_.begin(); it != items_.end() && &*it != &item;) {
                if (it->stamp == item.stamp || bytes_ + needed <= budget_) {
                    break;
                }
                if (it->surface) {
                    bytes_ -= it->surface->bytes;
                    SurfaceRef dropped = it->surface->surface;
                    const uint32_t droppedStamp = it->surfaceStamp;
                    it = items_.erase(it);
                    releaseSurfaceIfUnused(std::move(dropped), droppedStamp, nullptr);
                } else {
                    ++it;
                }
            }
        }
        if (bytes_ + needed <= budget_) {
            item.surface = std::move(surface);
            item.surfaceStamp = seed_;
            bytes_ += needed;
        }
    }

    static constexpr uint32_t kMaxUnusedUpdates = 29;
    static constexpr uint64_t kDefaultBudgetBytes = 8 * 1024 * 1024;

    /// Evicts items from the least recent end while `purge` is set, while unused for more than
    /// `kMaxUnusedUpdates` updates, or while total retained bytes exceed the budget.
    void collect(bool purge) {
        while (!items_.empty()) {
            Item &oldest = items_.front();
            if (!purge && (uint32_t)(seed_ - oldest.stamp) <= kMaxUnusedUpdates && bytes_ <= budget_) {
                break;
            }
            SurfaceRef dropped;
            uint32_t droppedStamp = 0;
            if (oldest.surface) {
                bytes_ -= oldest.surface->bytes;
                dropped = oldest.surface->surface;
                droppedStamp = oldest.surfaceStamp;
            }
            items_.pop_front();
            releaseSurfaceIfUnused(std::move(dropped), droppedStamp, nullptr);
        }
    }

    /// Frees every item.
    void clear() {
        items_.clear();
        deferredReleases_.clear();
        bytes_ = 0;
    }

    /// Defers release of a surface drawn for the current frame (not retained in the cache, or evicted
    /// after being used in the same frame) until frame traversal clears.
    void deferRelease(SurfaceRef surface) {
        if (releaseCallback_ && surface) {
            deferredReleases_.push_back(std::move(surface));
        }
    }

    /// Releases deferred surfaces that are no longer referenced by any cached item.
    void releaseDeferredSurfaces() {
        if (deferredReleases_.empty()) {
            return;
        }
        auto pending = std::move(deferredReleases_);
        deferredReleases_.clear();
        if (!releaseCallback_) {
            return;
        }
        for (SurfaceRef &dropped : pending) {
            if (!dropped || isReferenced(dropped->backendObject(), nullptr)) {
                continue;
            }
            releaseCallback_(dropped);
        }
    }

private:
    bool isReferenced(const void *object, const Item *skip) const {
        for (const Item &other : items_) {
            if (&other != skip && other.surface && other.surface->surface &&
                other.surface->surface->backendObject() == object) {
                return true;
            }
        }
        return false;
    }

    void releaseSurfaceIfUnused(SurfaceRef dropped, uint32_t droppedStamp, const Item *skip) {
        if (!releaseCallback_ || !dropped) {
            return;
        }
        if (droppedStamp == seed_) {
            deferredReleases_.push_back(std::move(dropped));
            return;
        }
        if (isReferenced(dropped->backendObject(), skip)) {
            return;
        }
        releaseCallback_(dropped);
    }

    std::list<Item> items_;
    std::vector<SurfaceRef> deferredReleases_;
    uint64_t bytes_ = 0;
    uint64_t budget_ = kDefaultBudgetBytes;
    uint32_t seed_ = 0;
    bool storesSurfaces_ = true;
    uint64_t misses_ = 0;
    std::function<void(const SurfaceRef &)> releaseCallback_;
};

} // namespace ipr::rendering
