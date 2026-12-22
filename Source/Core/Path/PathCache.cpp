//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Path/PathCache.h"
#include <cmath>
#include <tuple>

namespace ipr::path {
namespace {

auto requestKey(const TopologyRequest &r) {
    return std::make_tuple(r.fill, r.fillRule, r.stroke, r.strokeStyle.width, r.strokeStyle.join,
                          r.strokeStyle.cap, r.strokeStyle.miterLimit, r.unionSet, r.separateSets);
}

auto policyKey(const PreparationPolicy &p) {
    return std::make_tuple(p.fillSagitta, p.fillMaxTurning, p.strokeSagitta, p.maxRefinements);
}

} // namespace

std::shared_ptr<const PathTopology> PathTopologyCache::get(
    const Data &path,
    uint64_t snapshot,
    uint64_t revision,
    double scale,
    const TopologyRequest &request,
    const PreparationPolicy &policy
) {
    if (!std::isfinite(scale) || !std::isfinite(request.strokeStyle.width) ||
        !std::isfinite(request.strokeStyle.miterLimit) || !std::isfinite(policy.fillSagitta) ||
        !std::isfinite(policy.strokeSagitta) || !std::isfinite(policy.fillMaxTurning)) {
        auto failure = std::make_shared<PathTopology>();
        failure->diagnostic = "path preparation key contains a non-finite value";
        return failure;
    }
    std::lock_guard<std::mutex> guard(mutex_);
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->snapshot == snapshot && it->revision == revision && it->scale == scale &&
            requestKey(it->request) == requestKey(request) && policyKey(it->policy) == policyKey(policy)) {
            auto topology = it->topology;
            entries_.splice(entries_.begin(), entries_, it);
            return topology;
        }
    }
    auto topology = prepareTopology(path, scale, request, policy);
    ++preparationCount_;
    entries_.push_front({ snapshot, revision, scale, request, policy, topology });
    if (entries_.size() > 2) {
        entries_.pop_back();
    }
    return topology;
}

void PathTopologyCache::clear() {
    std::lock_guard<std::mutex> guard(mutex_);
    entries_.clear();
}

size_t PathTopologyCache::preparationCount() const {
    std::lock_guard<std::mutex> guard(mutex_);
    return preparationCount_;
}

size_t PathTopologyCache::entryCount() const {
    std::lock_guard<std::mutex> guard(mutex_);
    return entries_.size();
}

} // namespace ipr::path
