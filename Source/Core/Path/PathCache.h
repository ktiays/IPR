//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <list>
#include <mutex>
#include "Path/PathTopology.h"

namespace ipr::path {

/// Two recent preparation keys per immutable snapshot owner. Published geometry never changes.
class PathTopologyCache {
public:
    std::shared_ptr<const PathTopology> get(
        const Data &path,
        uint64_t snapshot,
        uint64_t revision,
        double scale,
        const TopologyRequest &request,
        const PreparationPolicy &policy
    );
    void clear();
    size_t preparationCount() const;
    size_t entryCount() const;

private:
    struct Entry {
        uint64_t snapshot;
        uint64_t revision;
        double scale;
        TopologyRequest request;
        PreparationPolicy policy;
        std::shared_ptr<const PathTopology> topology;
    };
    mutable std::mutex mutex_;
    std::list<Entry> entries_;
    size_t preparationCount_ = 0;
};

} // namespace ipr::path
