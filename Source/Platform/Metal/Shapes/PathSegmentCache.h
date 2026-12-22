//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Path/PathSegmentCache.h"
#import <Metal/Metal.h>

namespace ipr::metal {

struct PathCacheStatistics {
    size_t preparations;
    size_t materializations;
    size_t uploads;
};

struct PathSegmentCacheEntry : path::PathSegmentCacheEntry {
    id<MTLBuffer> buffer = nil;
    id<MTLDevice> device = nil;
};

// CPU geometry stays immutable. Only a successful upload replaces the device buffer.
class PathSegmentCache {
public:
    void clear() { entries_.clear(); }
    size_t materializationCount() const { return entries_.materializationCount(); }
    size_t uploadCount() const { return uploadCount_; }
    size_t entryCount() const { return entries_.entryCount(); }
    std::shared_ptr<PathSegmentCacheEntry> entryForTopology(std::shared_ptr<const path::PathTopology> topology, path::Vec2 origin, bool sdg) {
        return entries_.entryForTopology(std::move(topology), origin, sdg);
    }
    id<MTLBuffer> bufferForEntry(const std::shared_ptr<PathSegmentCacheEntry> &entry, id<MTLDevice> device);

private:
    path::PathSegmentCache<PathSegmentCacheEntry> entries_;
    size_t uploadCount_ = 0;
};

} // namespace ipr::metal
