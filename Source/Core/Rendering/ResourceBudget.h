//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <unordered_map>

namespace ipr::rendering {

/// The renderer's resident resources, by owner.
enum class ResourceCategory : uint8_t {
    /// Content atlases and dedicated content textures.
    Atlas,
    /// The transient texture pool, idle and in use.
    Pool,
    /// The renderer's frame target, drawn into when the drawable cannot be sampled.
    FrameTarget,
    /// Offscreen subtree rasters kept by the raster cache.
    Raster,
    /// Backdrop group buffers kept between frames: captures, filtered outputs and glass chains.
    Backdrop,
    /// Decoded image textures retained by content rasterizers.
    DecodedImages,
    /// Released resources a submission the GPU has not completed still reads.
    Retired,
    /// Ordinary shadow masks and the Gaussian lookup retained by the backend.
    Shadow,
};

inline constexpr size_t resourceCategoryCount = static_cast<size_t>(ResourceCategory::Shadow) + 1;

const char *resourceCategoryName(ResourceCategory category);

/// One byte budget over every resident resource of a renderer.
///
/// Categories whose owners keep their own policy (the pool trims to its working set, atlases
/// pack by page, decoded images live as long as their content, the ordinary shadow cache follows its
/// native retention rules) report their bytes each frame. Caches of results that can be rendered again (layer
/// rasters, backdrop results) hold *entries*: they are admitted against the room the reported
/// categories leave, evicted least recently used first across caches, and their bytes stay
/// counted as retired until the last submission that read them completes.
///
/// Admission is cost- and reuse-aware. Each entry has a value per byte: the regeneration cost its
/// owner estimated, times one plus the number of frames that reused it, divided by its bytes and
/// by one plus the frames since its last use. A new entry may evict only entries the current frame
/// has not used, no submission in flight reads, and whose value per byte is below its own; when
/// those do not free enough room, nothing is evicted and the entry is rejected. At the end of a
/// frame, entries are evicted least recently used first, regardless of value, until the resident
/// total fits, so growth of a reported category (a pool working set) takes room from the caches.
///
/// Every method runs on the rendering thread.
class ResourceBudget {
    public:
    using EntryID = uint64_t;
    /// Drops the entry from its cache; called only by the budget, which accounts for its bytes.
    using Evict = std::function<void(EntryID)>;

    struct Statistics {
        uint64_t admissions = 0;
        uint64_t rejections = 0;
        uint64_t evictions = 0;
        uint64_t evictedBytes = 0;
    };

    explicit ResourceBudget(uint64_t totalBytes = 0) : totalBytes_(totalBytes) {}

    /// 0 disables admission control and trimming; entries are still counted.
    void setTotalBytes(uint64_t bytes) {
        totalBytes_ = bytes;
    }

    uint64_t totalBytes() const {
        return totalBytes_;
    }

    /// Registers the cache that owns a category's entries.
    void setEvict(ResourceCategory category, Evict evict);

    /// The resident bytes of a category whose owner keeps its own policy. For `Retired`, the
    /// reported bytes add to the entries retired by the budget.
    void setReportedBytes(ResourceCategory category, uint64_t bytes);

    uint64_t bytes(ResourceCategory category) const;
    uint64_t residentBytes() const;

    /// Bytes of entries evicted or released while a submission still reads them.
    uint64_t retiredEntryBytes() const {
        return retiredBytes_;
    }

    size_t entryCount() const {
        return entries_.size();
    }

    const Statistics &statistics() const {
        return statistics_;
    }

    void resetStatistics() {
        statistics_ = {};
    }

    /// Admits an entry of `bytes` whose regeneration costs `cost` (any unit consistent across
    /// categories; the renderer uses pixels times the work per pixel). Returns its ID, or 0 when
    /// it was rejected.
    EntryID admit(ResourceCategory category, uint64_t bytes, double cost);

    /// The current frame reused the entry.
    void use(EntryID id);

    /// The entry's cache dropped it (its layer left the scene or its key changed).
    void release(EntryID id);

    /// Ends the frame committed as `submission` (0 when nothing was committed): entries the frame
    /// admitted or used are read until it completes. Then trims to the total.
    void endFrame(uint64_t submission);

    /// Releases retired entries of every submission up to `submission`, which has completed.
    void completeSubmission(uint64_t submission);

    /// Evicts every entry (memory pressure). Entries in flight stay counted until they complete.
    void evictAll();

    private:
    struct Entry {
        ResourceCategory category;
        uint64_t bytes = 0;
        double cost = 0;
        uint64_t reuses = 0;
        uint64_t lastUsedFrame = 0;
        uint64_t lastSubmission = 0;
    };

    struct Retired {
        uint64_t submission = 0;
        uint64_t bytes = 0;
    };

    double valuePerByte(const Entry &entry) const;
    bool inFlight(const Entry &entry) const;
    void remove(std::unordered_map<EntryID, Entry>::iterator entry, bool evicted);

    uint64_t totalBytes_ = 0;
    std::array<uint64_t, resourceCategoryCount> reported_{};
    std::array<uint64_t, resourceCategoryCount> entryBytes_{};
    std::array<Evict, resourceCategoryCount> evict_{};
    std::unordered_map<EntryID, Entry> entries_;
    std::deque<Retired> retired_;
    uint64_t retiredBytes_ = 0;
    uint64_t nextID_ = 1;
    uint64_t frame_ = 1;
    uint64_t completedSubmission_ = 0;
    Statistics statistics_;
};

/// The default total for a device with `physicalMemory` bytes: a sixteenth of it, between 256 MB
/// and 1 GB. `IPR_RESOURCE_BUDGET_MB` overrides it.
uint64_t defaultResourceBudgetBytes(uint64_t physicalMemory);

} // namespace ipr::rendering
