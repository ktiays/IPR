//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SceneSnapshot.h"
#include "Scene/Filter.h"
#include "Scene/Layer.h"
#include <memory>
#include <unordered_map>

namespace ipr::rendering {

/// Accepted source declarations, retaining every consuming filter occurrence.
/// Bindings do not alter ordinary display ownership.
class FilterBindings {
public:
    struct Use {
        std::shared_ptr<Layer> consumer;
        std::shared_ptr<Filter> filter;
    };

    /// Accepts the composition's bindings; `reject` receives every refused declaration with the
    /// reason, in declaration order.
    template <class Reject>
    void build(const SceneSnapshot &scene, Reject reject) {
        uses_.clear();
        const auto &sources = scene.filterSources();
        const auto &statuses = scene.composition().bindings;
        for (size_t index = 0; index < sources.size() && index < statuses.size(); ++index) {
            const auto &binding = sources[index];
            if (statuses[index] == BindingStatus::Accepted) {
                uses_[binding.source].push_back(Use{binding.consumer, binding.filter});
            } else {
                reject(binding, statuses[index]);
            }
        }
    }

    void clear() { uses_.clear(); }

    /// True when at least one filter reads this model.
    bool isSource(const std::shared_ptr<Layer> &layer) const { return uses_.count(layer) > 0; }
    /// True when this filter occurrence declares the source.
    bool binds(const std::shared_ptr<Filter> &filter, const std::shared_ptr<Layer> &consumer, const std::shared_ptr<Layer> &source) const {
        const auto found = uses_.find(source);
        if (found == uses_.end()) {
            return false;
        }
        for (const auto &use : found->second) {
            if (use.consumer == consumer && use.filter == filter) {
                return true;
            }
        }
        return false;
    }
    const std::unordered_map<std::shared_ptr<Layer>, std::vector<Use>> &uses() const { return uses_; }

private:
    std::unordered_map<std::shared_ptr<Layer>, std::vector<Use>> uses_;
};

} // namespace ipr::rendering
