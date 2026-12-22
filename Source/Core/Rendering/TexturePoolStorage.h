//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameMetrics.h"
#include "Rendering/SurfaceRegistry.h"
#include <algorithm>
#include <array>
#include <memory>
#include <unordered_map>
#include <vector>

namespace ipr::rendering {

// Backend format and usage values are equality keys only; storage never interprets them.
// `mipmapped` resources are allocated at their exact size (mip generation must not see padding)
// and never satisfy a plain request; `cpuWritable` resources are never folded with GPU-only ones.
struct TexturePoolKey {
    size_t width;
    size_t height;
    uint64_t format;
    uint64_t usage;
    bool mipmapped = false;
    bool cpuWritable = false;
    bool operator==(const TexturePoolKey &) const = default;
};

/// The part of a request that resources never substitute across.
struct TexturePoolClass {
    uint64_t format;
    uint64_t usage;
    bool mipmapped;
    bool cpuWritable;
    bool operator==(const TexturePoolClass &) const = default;
};

inline TexturePoolClass classOf(const TexturePoolKey &key) {
    return {key.format, key.usage, key.mipmapped, key.cpuWritable};
}

struct TexturePoolClassHash {
    size_t operator()(const TexturePoolClass &key) const noexcept {
        return std::hash<uint64_t>()(key.format) ^ (std::hash<uint64_t>()(key.usage) << 1) ^
            (static_cast<size_t>(key.mipmapped) << 2) ^ (static_cast<size_t>(key.cpuWritable) << 3);
    }
};

struct TexturePoolKeyHash {
    size_t operator()(const TexturePoolKey &key) const noexcept {
        return std::hash<size_t>()(key.width) ^ (std::hash<size_t>()(key.height) << 1) ^
            TexturePoolClassHash()(classOf(key));
    }
};

// Resource ownership and frame reuse policy, independent of native allocation APIs.
//
// Three figures are tracked separately: resident bytes (everything the pool holds), in-use bytes
// (checked out for encoding) and the peaks of both within a frame. A byte budget bounds the
// *idle* pool: at `endFrame`, after every resource has been returned, least recently used entries
// are dropped until resident bytes fit the trim target. The target is the budget or, while the
// last few frames needed more than that, their working set: the bytes of every entry a frame
// touched (mid-frame release lets one entry serve several passes, so this is the resident set the
// frame needed, at least its in-use peak, and evicting any of it would only make the next frame
// allocate it again). Once the scene rests the window empties and the pool shrinks to the budget. During a
// frame, resources still checked out are never evicted; free entries may be dropped on a miss to
// make room, and if the frame still needs more it allocates anyway and reports the overrun.
// Dropped resources are handed back to the caller, which owns their remaining lifetime (a
// submitted command buffer may still retain them).
template <typename Resource>
class TexturePoolStorage {
public:
    struct EndFrameStatistics {
        uint64_t evictedTextures = 0;
        uint64_t evictedBytes = 0;
        uint64_t idleBytes = 0;
        /// Resources dropped during the frame and at its end, for in-flight accounting.
        std::vector<Resource> evicted;
        std::vector<uint64_t> evictedResourceBytes;
    };

    /// Attaching a frame's metrics also starts that frame's peak tracking.
    void setFrameMetrics(std::shared_ptr<FrameMetrics> metrics) {
        frameMetrics_ = std::move(metrics);
        peakInUseBytes_ = inUseBytes_;
        peakResidentBytes_ = residentBytes_;
        overrunBytes_ = 0;
    }
    /// 0 disables the budget.
    void setByteBudget(uint64_t bytes) { byteBudget_ = bytes; }
    uint64_t byteBudget() const { return byteBudget_; }
    uint64_t residentBytes() const { return residentBytes_; }
    uint64_t inUseBytes() const { return inUseBytes_; }
    uint64_t peakInUseBytes() const { return peakInUseBytes_; }
    uint64_t peakResidentBytes() const { return peakResidentBytes_; }
    uint64_t budgetOverrunBytes() const { return overrunBytes_; }
    /// Largest touched set of the recent frames; the pool keeps at least this much resident.
    uint64_t workingSetBytes() const {
        uint64_t result = 0;
        for (const uint64_t peak : recentPeaks_) {
            result = std::max(result, peak);
        }
        return result;
    }
    /// The resident size the idle pool is trimmed to: the budget, or the working set if larger.
    /// The working set is not capped: a frame whose touched set exceeds the budget would
    /// otherwise evict and re-allocate the difference every frame, and that churn costs more
    /// (CPU, textures retired in flight, the driver's footprint) than holding the set for the
    /// four frames of the window. Once the scene rests the window empties and the pool shrinks
    /// to the budget.
    uint64_t trimTargetBytes() const { return std::max(byteBudget_, std::max(workingSetBytes(), peakInUseBytes_)); }

    template <typename Allocate, typename AllocatedBytes>
    Resource acquire(
        TexturePoolKey key,
        Allocate allocate,
        AllocatedBytes allocatedBytes,
        bool matchBucketSize = false,
        bool exactDimensions = false
    ) {
        if (key.width == 0 || key.height == 0) {
            return {};
        }
        if (frameMetrics_) {
            ++frameMetrics_->poolAcquisitions;
        }
        if (!key.mipmapped && !exactDimensions) {
            key.width = pooledTextureDimension(key.width);
            key.height = pooledTextureDimension(key.height);
        }
        auto &entries = pool_[classOf(key)];
        // Best fit: the smallest free resource that covers the request within a 2.25x area cap
        // (1.5x per side). Consumers already tolerate oversize resources because bucketing
        // oversizes them. Mipmapped resources must match exactly. Among fits, a resource this
        // frame already used (released mid-frame) comes first, so a frame recycles the few it
        // needs at once instead of touching every idle resource of the class; the untouched ones
        // are then trimmed at frame end.
        Entry *best = nullptr;
        bool bestTouched = false;
        const uint64_t requested = static_cast<uint64_t>(key.width) * key.height;
        for (auto &entry : entries) {
            if (entry.inUse || entry.width < key.width || entry.height < key.height) {
                continue;
            }
            const uint64_t area = static_cast<uint64_t>(entry.width) * entry.height;
            if ((key.mipmapped || matchBucketSize || exactDimensions) ? area != requested : area * 4 > requested * 9) {
                continue;
            }
            const bool touched = entry.lastUsedFrame == currentFrame_;
            if (!best || (touched && !bestTouched) ||
                (touched == bestTouched && area < static_cast<uint64_t>(best->width) * best->height)) {
                best = &entry;
                bestTouched = touched;
            }
        }
        if (best) {
            best->inUse = true;
            best->lastUsedFrame = currentFrame_;
            checkOut(best->bytes);
            if (frameMetrics_) {
                ++frameMetrics_->poolHits;
            }
            return best->resource;
        }
        Resource resource = allocate(key);
        if (!resource) {
            return {};
        }
        const uint64_t bytes = allocatedBytes(resource);
        if (frameMetrics_) {
            ++frameMetrics_->poolAllocations;
            frameMetrics_->poolAllocatedBytes += bytes;
        }
        pool_[classOf(key)].push_back({resource, currentFrame_, true, bytes, key.width, key.height});
        residentBytes_ += bytes;
        peakResidentBytes_ = std::max(peakResidentBytes_, residentBytes_);
        checkOut(bytes);
        // Over budget: drop free resources, oldest first, until the new one fits. Checked-out
        // resources are protected, and so are resources used within the working-set window:
        // released mid-frame or by the last few frames, they are the ones this frame's later
        // passes reuse, and evicting them here would immediately reallocate the same sizes.
        // A frame that needs more than the budget keeps allocating and reports the excess;
        // frame end trims back to the working set.
        if (byteBudget_ && residentBytes_ > trimTargetBytes()) {
            evictFree(residentBytes_ - trimTargetBytes(), true);
        }
        if (byteBudget_ && residentBytes_ > byteBudget_) {
            overrunBytes_ = std::max(overrunBytes_, residentBytes_ - byteBudget_);
        }
        return resource;
    }

    /// True when the resource was checked out of this pool and is now free; false for a
    /// resource the pool does not own or that was already free.
    bool release(const TexturePoolKey &key, Resource resource) {
        auto found = pool_.find(classOf(key));
        if (found == pool_.end()) {
            return false;
        }
        for (auto &entry : found->second) {
            if (entry.resource == resource) {
                if (entry.inUse) {
                    entry.inUse = false;
                    inUseBytes_ -= entry.bytes;
                    return true;
                }
                return false;
            }
        }
        return false;
    }

    bool removeForPersistentUse(const TexturePoolKey &key, Resource resource) {
        auto found = pool_.find(classOf(key));
        if (found == pool_.end()) {
            return false;
        }
        auto &entries = found->second;
        for (auto it = entries.begin(); it != entries.end(); ++it) {
            if (it->resource == resource && it->inUse) {
                inUseBytes_ -= it->bytes;
                residentBytes_ -= it->bytes;
                entries.erase(it);
                if (entries.empty()) {
                    pool_.erase(found);
                }
                return true;
            }
        }
        return false;
    }

    /// Returns a resource `removeForPersistentUse` took out of the pool as a free entry, used this
    /// frame, so later requests of its class reuse it instead of allocating. False when the pool
    /// already holds it.
    bool returnFromPersistentUse(const TexturePoolKey &key, Resource resource, uint64_t bytes) {
        auto &entries = pool_[classOf(key)];
        for (const auto &entry : entries) {
            if (entry.resource == resource) {
                return false;
            }
        }
        entries.push_back({std::move(resource), currentFrame_, false, bytes, key.width, key.height});
        residentBytes_ += bytes;
        peakResidentBytes_ = std::max(peakResidentBytes_, residentBytes_);
        return true;
    }

    /// Frames a free entry survives unused before eviction (a surface unused for three subsequent
    /// frames is released at the end of the third). The working-set window covers the same frames.
    static constexpr size_t kFreeLifetimeFrames = 4;

    /// Returns every resource, evicts entries no frame used within `kFreeLifetimeFrames`, then
    /// evicts least recently used entries until the idle pool fits the budget. An optional byte reserve
    /// can retain older entries for up to 32 submitted updates. Reports what was
    /// dropped during the whole frame and what stays resident.
    EndFrameStatistics endFrame(uint64_t idleReserveBytes = 0) {
        ++currentFrame_;
        uint64_t reserved = 0;
        for (auto &pair : pool_) {
            for (auto it = pair.second.begin(); it != pair.second.end();) {
                it->inUse = false;
                const size_t age = currentFrame_ - it->lastUsedFrame;
                if (idleReserveBytes && age >= kFreeLifetimeFrames && age < 32) {
                    reserved += it->bytes;
                    ++it;
                } else if (age >= kFreeLifetimeFrames) {
                    drop(it->resource, it->bytes);
                    it = pair.second.erase(it);
                } else {
                    ++it;
                }
            }
        }
        inUseBytes_ = 0;
        // Intermittent whole-frame draws reuse a bounded part of the older working set.
        // The oldest free entries are exactly those counted in reserved.
        if (reserved > idleReserveBytes) {
            evictFree(reserved - idleReserveBytes);
        }
        uint64_t touched = 0;
        for (const auto &pair : pool_) {
            for (const auto &entry : pair.second) {
                if (entry.lastUsedFrame + 1 == currentFrame_) {
                    touched += entry.bytes;
                }
            }
        }
        recentPeaks_[currentFrame_ % recentPeaks_.size()] = std::max(touched, peakInUseBytes_);
        peakInUseBytes_ = 0;
        if (byteBudget_ && residentBytes_ > trimTargetBytes()) {
            evictFree(residentBytes_ - trimTargetBytes());
        }
        for (auto it = pool_.begin(); it != pool_.end();) {
            if (it->second.empty()) {
                it = pool_.erase(it);
            } else {
                ++it;
            }
        }
        EndFrameStatistics statistics;
        statistics.evictedTextures = evictedThisFrame_.size();
        for (const uint64_t bytes : evictedBytesThisFrame_) {
            statistics.evictedBytes += bytes;
        }
        statistics.idleBytes = residentBytes_;
        statistics.evicted = std::move(evictedThisFrame_);
        statistics.evictedResourceBytes = std::move(evictedBytesThisFrame_);
        evictedThisFrame_.clear();
        evictedBytesThisFrame_.clear();
        return statistics;
    }

    void purge() {
        pool_.clear();
        currentFrame_ = 0;
        residentBytes_ = inUseBytes_ = 0;
        peakInUseBytes_ = peakResidentBytes_ = overrunBytes_ = 0;
        recentPeaks_.fill(0);
        evictedThisFrame_.clear();
        evictedBytesThisFrame_.clear();
    }

    size_t count() const {
        size_t result = 0;
        for (const auto &pair : pool_) {
            result += pair.second.size();
        }
        return result;
    }

    template <typename ByteSize>
    uint64_t totalBytes(ByteSize byteSize) const {
        uint64_t result = 0;
        for (const auto &pair : pool_) {
            for (const auto &entry : pair.second) {
                result += byteSize(entry.resource);
            }
        }
        return result;
    }

    /// Resident entries by class, for diagnostics: (class, count, inUse count, bytes).
    template <typename Visitor>
    void visitClasses(Visitor visitor) const {
        for (const auto &pair : pool_) {
            size_t inUse = 0;
            uint64_t bytes = 0;
            for (const auto &entry : pair.second) {
                inUse += entry.inUse ? 1 : 0;
                bytes += entry.bytes;
            }
            visitor(pair.first, pair.second.size(), inUse, bytes);
        }
    }

    /// Every resident entry: (class, width, height, inUse, bytes).
    template <typename Visitor>
    void visitEntries(Visitor visitor) const {
        for (const auto &pair : pool_) {
            for (const auto &entry : pair.second) {
                visitor(pair.first, entry.width, entry.height, entry.inUse, entry.bytes);
            }
        }
    }

private:
    struct Entry {
        Resource resource;
        size_t lastUsedFrame;
        bool inUse;
        uint64_t bytes;
        size_t width;
        size_t height;
    };
    void checkOut(uint64_t bytes) {
        inUseBytes_ += bytes;
        peakInUseBytes_ = std::max(peakInUseBytes_, inUseBytes_);
        if (byteBudget_ && residentBytes_ > byteBudget_) {
            overrunBytes_ = std::max(overrunBytes_, residentBytes_ - byteBudget_);
        }
    }
    void drop(Resource resource, uint64_t bytes) {
        residentBytes_ -= bytes;
        evictedThisFrame_.push_back(std::move(resource));
        evictedBytesThisFrame_.push_back(bytes);
        if (frameMetrics_) {
            ++frameMetrics_->poolEvictions;
            frameMetrics_->poolEvictedBytes += bytes;
        }
    }
    /// Drops free entries, least recently used first, until `bytes` have been freed or none are
    /// free. Never touches checked-out entries, nor entries used within the working-set window
    /// when `protectRecentFrames` is set.
    void evictFree(uint64_t bytes, bool protectRecentFrames = false) {
        uint64_t freed = 0;
        while (freed < bytes) {
            std::vector<Entry> *entries = nullptr;
            size_t index = 0;
            size_t oldest = 0;
            for (auto &pair : pool_) {
                for (size_t i = 0; i < pair.second.size(); ++i) {
                    const auto &entry = pair.second[i];
                    if (entry.inUse || (protectRecentFrames && entry.lastUsedFrame + recentPeaks_.size() > currentFrame_)) {
                        continue;
                    }
                    if (!entries || entry.lastUsedFrame < oldest) {
                        entries = &pair.second;
                        index = i;
                        oldest = entry.lastUsedFrame;
                    }
                }
            }
            if (!entries) {
                return;
            }
            freed += (*entries)[index].bytes;
            drop((*entries)[index].resource, (*entries)[index].bytes);
            entries->erase(entries->begin() + static_cast<std::ptrdiff_t>(index));
        }
    }
    std::unordered_map<TexturePoolClass, std::vector<Entry>, TexturePoolClassHash> pool_;
    size_t currentFrame_ = 0;
    std::shared_ptr<FrameMetrics> frameMetrics_;
    uint64_t byteBudget_ = 0;
    uint64_t residentBytes_ = 0;
    uint64_t inUseBytes_ = 0;
    uint64_t peakInUseBytes_ = 0;
    uint64_t peakResidentBytes_ = 0;
    uint64_t overrunBytes_ = 0;
    std::vector<Resource> evictedThisFrame_;
    std::vector<uint64_t> evictedBytesThisFrame_;
    /// In-use peaks of the most recent frames; the window covers frames still in flight.
    std::array<uint64_t, kFreeLifetimeFrames> recentPeaks_{};
};

} // namespace ipr::rendering
