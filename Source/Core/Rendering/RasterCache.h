//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/ContextMapping.h"
#include "Rendering/RasterGeometry.h"
#include "Rendering/ResourceBudget.h"
#include "Scene/Layer.h"
#include <functional>
#include <optional>
#include <unordered_map>

namespace ipr::rendering {

struct RasterCacheKey {
    uint64_t revision;
    RasterRect raster;
    double scale;
    /// Hash of execution-instance visibility and descendant routing; not a monotonic revision.
    uint64_t routingSignature = 0;
    /// Where the raster lies on the target's pixel grid (its context's `targetMapping`), for a
    /// raster holding a filter that reads the grid (`Filter::readsTargetPixelGrid`); none otherwise.
    std::optional<ContextMapping> targetPixelGrid;
    /// Nonzero for the unchanged texels and sampling geometry of a shared backdrop member.
    uint64_t backdropInputVersion = 0;

    /// Whether two rasters lie at the same place on the grid their grid-reading filters align to:
    /// the target's, through the whole translation; for a raster laid out in a layer's space under
    /// a scale, that space's own grid, where the drawable's origin lies at the mapping's `origin`
    /// whatever the scale (`VariableBlurFilter`, `BlurPassSequence`).
    static bool samePixelGrid(const std::optional<ContextMapping> &a, const std::optional<ContextMapping> &b) {
        if (!a || !b) {
            return !a && !b;
        }
        if (a->isTranslation() != b->isTranslation()) {
            return false;
        }
        return a->isTranslation() ? *a == *b : a->origin.x == b->origin.x && a->origin.y == b->origin.y;
    }

    /// A raster's pixels depend on its extent, its subpixel phase and which window of the layer
    /// it holds, not on where it is placed: a layer moved by whole pixels reuses its raster at the
    /// new position while it holds the same window. A raster holding a filter that reads the
    /// target's pixel grid depends on its placement too.
    bool operator==(const RasterCacheKey &other) const {
        return backdropInputVersion == other.backdropInputVersion && revision == other.revision && routingSignature == other.routingSignature &&
               scale == other.scale &&
               raster.phaseX == other.raster.phaseX && raster.phaseY == other.raster.phaseY &&
               raster.pixelWidth == other.raster.pixelWidth &&
               raster.pixelHeight == other.raster.pixelHeight && raster.cropX == other.raster.cropX &&
               raster.cropY == other.raster.cropY && samePixelGrid(targetPixelGrid, other.targetPixelGrid);
    }
};

/// Why a result was not found: no entry for the layer, an entry with the same key still
/// establishing stability, or the first difference from the stored key (a layer raster's
/// revision, routing or geometry; a backdrop result's dependencies).
enum class RasterCacheMiss : uint8_t {
    absent,
    pending,
    revision,
    geometry,
    dependencies,
    routing,
};

inline RasterCacheMiss keyDifference(const RasterCacheKey &stored, const RasterCacheKey &requested) {
    if (stored.revision != requested.revision) {
        return RasterCacheMiss::revision;
    }
    if (stored.routingSignature != requested.routingSignature) {
        return RasterCacheMiss::routing;
    }
    return RasterCacheMiss::geometry;
}

/// Cache policy is independent of the stored backend resource and of the key type: `Key` is
/// compared with `==` (a `RasterCacheKey` for layer rasters). The backend transfers ownership only after two identical observations; failed
/// transfers discard the observation so a later frame must establish stability again.
///
/// A cache attached to a `ResourceBudget` also admits each stored resource through it, reports
/// every reuse, and drops an entry when the budget evicts it; `budget` stays the cap on the
/// cache's own bytes.
template<typename Resource, typename Key = RasterCacheKey>
class RasterCache {
public:
    static constexpr uint64_t budget = 32 * 1024 * 1024;

    void attachBudget(ResourceBudget *resourceBudget, ResourceCategory category) {
        clear();
        resourceBudget_ = resourceBudget;
        category_ = category;
        if (resourceBudget_) {
            resourceBudget_->setEvict(category, [this](ResourceBudget::EntryID id) {
                for (auto it = entries_.begin(); it != entries_.end(); ++it) {
                    if (it->second.budgetEntry == id) {
                        std::shared_ptr<Resource> dropped = std::move(it->second.resource);
                        const uint64_t lastUsed = it->second.lastUsed;
                        bytes_ -= it->second.bytes;
                        entries_.erase(it);
                        if (releaseCallback_ && dropped && lastUsed < clock_) {
                            releaseCallback_(dropped);
                        }
                        return;
                    }
                }
            });
        }
    }

    /// Invoked when an evicted or replaced resource from a prior frame is dropped.
    void setReleaseCallback(std::function<void(const std::shared_ptr<Resource> &)> callback) {
        releaseCallback_ = std::move(callback);
    }

    void clear() {
        for (auto &[layer, entry] : entries_) {
            releaseBudgetEntry(entry);
        }
        entries_.clear();
        bytes_ = 0;
    }

    uint64_t bytes() const { return bytes_; }

    template<typename ContainsLayer>
    void beginFrame(ContainsLayer containsLayer) {
        clock_ += 1;
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (!containsLayer(it->first)) {
                erase(it);
            } else {
                ++it;
            }
        }
    }

    std::shared_ptr<Resource> find(const std::shared_ptr<Layer> &layer, const Key &key) {
        auto found = entries_.find(layer);
        if (found == entries_.end() || !found->second.resource || !(found->second.key == key)) {
            return nullptr;
        }
        found->second.lastUsed = clock_;
        if (resourceBudget_ && found->second.budgetEntry) {
            resourceBudget_->use(found->second.budgetEntry);
        }
        return found->second.resource;
    }

    /// Classifies a `find` that returned nothing; requires a `keyDifference` for `Key`.
    RasterCacheMiss missReason(const std::shared_ptr<Layer> &layer, const Key &key) const {
        const auto found = entries_.find(layer);
        if (found == entries_.end()) {
            return RasterCacheMiss::absent;
        }
        if (found->second.key == key) {
            return RasterCacheMiss::pending;
        }
        return keyDifference(found->second.key, key);
    }

    /// `cost` estimates what rendering the resource again costs, for the attached budget.
    template<typename RetainResource>
    void store(
        const std::shared_ptr<Layer> &layer,
        const Key &key,
        uint64_t bytes,
        RetainResource retainResource,
        double cost = 0
    ) {
        if (bytes > budget) {
            return;
        }
        auto old = entries_.find(layer);
        const bool stable = old != entries_.end() && old->second.key == key;
        if (old != entries_.end()) {
            erase(old);
        }
        if (!stable) {
            entries_.emplace(layer, Entry{key, clock_, 0, nullptr, 0});
            return;
        }
        while (bytes_ + bytes > budget && !entries_.empty()) {
            auto oldest = entries_.begin();
            for (auto it = entries_.begin(); it != entries_.end(); ++it) {
                if (it->second.lastUsed < oldest->second.lastUsed) {
                    oldest = it;
                }
            }
            erase(oldest);
        }
        // Admission precedes the transfer: a rejected resource stays in the backend's pool.
        ResourceBudget::EntryID budgetEntry = 0;
        if (resourceBudget_) {
            budgetEntry = resourceBudget_->admit(category_, bytes, cost);
            if (!budgetEntry) {
                return;
            }
        }
        auto resource = retainResource();
        if (!resource) {
            if (budgetEntry) {
                resourceBudget_->release(budgetEntry);
            }
            return;
        }
        entries_.emplace(layer, Entry{key, clock_, bytes, std::move(resource), budgetEntry});
        bytes_ += bytes;
    }

private:
    struct Entry {
        Key key;
        uint64_t lastUsed;
        uint64_t bytes;
        std::shared_ptr<Resource> resource;
        ResourceBudget::EntryID budgetEntry;
    };

    void releaseBudgetEntry(Entry &entry) {
        if (resourceBudget_ && entry.budgetEntry) {
            resourceBudget_->release(entry.budgetEntry);
            entry.budgetEntry = 0;
        }
    }

    template<typename Iterator>
    void erase(Iterator &it) {
        releaseBudgetEntry(it->second);
        std::shared_ptr<Resource> dropped = std::move(it->second.resource);
        const uint64_t lastUsed = it->second.lastUsed;
        bytes_ -= it->second.bytes;
        it = entries_.erase(it);
        if (releaseCallback_ && dropped && lastUsed < clock_) {
            releaseCallback_(dropped);
        }
    }

    std::unordered_map<std::shared_ptr<Layer>, Entry> entries_;
    uint64_t clock_ = 0;
    uint64_t bytes_ = 0;
    ResourceBudget *resourceBudget_ = nullptr;
    ResourceCategory category_ = ResourceCategory::Raster;
    std::function<void(const std::shared_ptr<Resource> &)> releaseCallback_;
};

} // namespace ipr::rendering
