//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Path/PathCache.h"
#include <cmath>
#include <optional>
#include <type_traits>

namespace ipr::path {

struct PathSegmentCacheEntry {
    std::shared_ptr<const PathTopology> topology;
    PathSegmentBuffer segments;
    Vec2 origin;
    bool sdg = false;
    std::optional<std::string> diagnostic;
};

// Backends may extend each entry with upload resources. The same LRU owns the complete
// entry, so an external reference retains both CPU data and resources after eviction.
template <typename Entry = PathSegmentCacheEntry>
class PathSegmentCache {
    static_assert(std::is_base_of_v<PathSegmentCacheEntry, Entry>);
public:
    void clear() { entries_.clear(); }
    size_t materializationCount() const { return materializationCount_; }
    size_t entryCount() const { return entries_.size(); }
    std::shared_ptr<Entry> entryForTopology(
        std::shared_ptr<const PathTopology> topology,
        Vec2 origin,
        bool sdg
    ) {
        if (!std::isfinite(origin.x) || !std::isfinite(origin.y)) {
            auto entry = std::make_shared<Entry>();
            entry->diagnostic = "path raster origin must be finite";
            return entry;
        }
        for (size_t i = 0; i < entries_.size(); ++i) {
            auto entry = entries_[i];
            if (entry->topology == topology && entry->origin == origin && entry->sdg == sdg) {
                entries_.erase(entries_.begin() + i);
                entries_.insert(entries_.begin(), entry);
                return entry;
            }
        }
        auto entry = std::make_shared<Entry>();
        entry->topology = topology;
        entry->origin = origin;
        entry->sdg = sdg;
        if (!topology || !topology->ok) {
            entry->diagnostic = "path topology is unavailable";
            return entry;
        }
        entry->segments = ipr::path::materializeSegments(*topology, origin, sdg);
        ++materializationCount_;
        if (!std::isfinite(entry->segments.storageErrorPixels)) {
            entry->diagnostic = "path segment storage error is not finite";
        }
        for (const auto &segment : entry->segments.segments) {
            if (!std::isfinite(segment.a.x) || !std::isfinite(segment.a.y) ||
                !std::isfinite(segment.b.x) || !std::isfinite(segment.b.y)) {
                entry->diagnostic = "path segment coordinates cannot be represented as finite floats";
                break;
            }
        }
        entries_.insert(entries_.begin(), entry);
        if (entries_.size() > 2) {
            entries_.pop_back();
        }
        return entry;
    }

private:
    std::vector<std::shared_ptr<Entry>> entries_;
    size_t materializationCount_ = 0;
};

} // namespace ipr::path
