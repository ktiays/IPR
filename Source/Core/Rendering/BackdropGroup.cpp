//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/BackdropGroup.h"
#include <algorithm>

namespace ipr::rendering {

namespace {

template <typename T> void removeExpired(std::vector<std::weak_ptr<T>> &list) {
    std::erase_if(list, [](const auto &element) { return element.expired(); });
}

} // namespace

std::shared_ptr<BackdropState>
BackdropLists::makeState(uint64_t layerID, float scale, BackdropGroupNamespace groupNamespace) {
    auto state = std::make_shared<BackdropState>();
    state->layerID = layerID;
    state->scale = scale;
    state->groupNamespace = groupNamespace;
    return state;
}

std::shared_ptr<BackdropState> BackdropLists::commitLayer(const std::shared_ptr<const BackdropLayer> &layer) {
    auto &entry = renderLayers_[layer->renderID()];
    if (entry.state && entry.revision == layer->backdropRevision() && !entry.layer.expired()) {
        return entry.state;
    }
    const uint64_t layerID = layer->renderID();
    const float scale = (float)layer->scale();
    const BackdropGroupNamespace groupNamespace = layer->groupNamespace();
    const std::optional<std::string> name =
        layer->allowsInPlaceFiltering() ? std::nullopt : layer->groupName();
    std::shared_ptr<BackdropState> state;
    if (name) {
        for (const auto &element : states_) {
            const auto candidate = element.lock();
            if (candidate && candidate->layerID == layerID && candidate->groupNamespace == groupNamespace &&
                candidate->scale == scale && !candidate->isSubState && candidate->group &&
                candidate->group->name() == name) {
                state = candidate;
                break;
            }
        }
    }
    if (!state) {
        state = makeState(layerID, scale, groupNamespace);
        state->group = retainGroup(name, groupNamespace, scale);
        removeExpired(states_);
        states_.push_back(state);
    }
    entry.layer = layer;
    entry.revision = layer->backdropRevision();
    entry.state = state;
    return state;
}

std::shared_ptr<BackdropState> BackdropLists::commitVibrantLayer(const std::shared_ptr<const Layer> &layer) {
    auto &entry = renderLayers_[layer->renderID()];
    if (entry.state && !entry.layer.expired()) {
        return entry.state;
    }
    auto state = makeState(layer->renderID(), 1, BackdropGroupNamespace::owningContext);
    state->group = retainGroupCommon(std::nullopt, BackdropGroupNamespace::owningContext, 1, false);
    removeExpired(states_);
    states_.push_back(state);
    entry.layer = layer;
    entry.revision = 0;
    entry.state = state;
    return state;
}

std::shared_ptr<BackdropState> BackdropLists::update(
    const std::shared_ptr<BackdropState> &state,
    const BackdropSourceKey &source,
    bool privateGroup,
    uint32_t seed
) {
    if (!state || source.empty()) {
        return state;
    }
    for (auto &subState : state->subStates) {
        if (subState.key == source) {
            subState.seed = seed;
            return subState.state;
        }
    }
    auto subState = makeState(state->layerID, state->scale, state->groupNamespace);
    subState->source = source;
    subState->isSubState = true;
    const std::optional<std::string> name = state->group ? state->group->name() : std::nullopt;
    if (privateGroup) {
        subState->group = std::make_shared<BackdropGroup>(name, state->groupNamespace, state->scale);
    } else {
        subState->group = retainGroup(name, state->groupNamespace, state->scale);
    }
    state->subStates.push_back({source, seed, subState});
    removeExpired(states_);
    states_.push_back(subState);
    return subState;
}

std::shared_ptr<BackdropGroup> BackdropLists::retainGroup(
    const std::optional<std::string> &name, BackdropGroupNamespace groupNamespace, float scale
) {
    return retainGroupCommon(name, groupNamespace, scale, true);
}

std::shared_ptr<BackdropGroup> BackdropLists::retainGroupCommon(
    const std::optional<std::string> &name, BackdropGroupNamespace groupNamespace, float scale, bool search
) {
    if (name && search) {
        for (const auto &element : groups_) {
            const auto group = element.lock();
            if (group && group->groupNamespace() == groupNamespace && group->name() == name &&
                group->scale() == scale) {
                return group;
            }
        }
    }
    auto group = std::make_shared<BackdropGroup>(name, groupNamespace, scale);
    removeExpired(groups_);
    groups_.push_back(group);
    return group;
}

void BackdropLists::finishUpdate(
    const std::vector<std::shared_ptr<BackdropState>> &records, uint32_t seed, const void *target
) {
    for (const auto &state : records) {
        BackdropGroup *group = state ? state->group.get() : nullptr;
        if (!group || group->updateSeed != seed) {
            continue;
        }
        if (group->finalizeSeed == seed || group->finalizeSeed == 0) {
            for (auto &item : group->items) {
                item.node = noNode;
                item.contained = false;
            }
            group->finalizeSeed = 0;
        }
        if (group->buffer && std::min(group->groupRect.size.width, group->groupRect.size.height) <= 0) {
            group->buffer.reset();
        }
        group->updateSeed = 0;
    }
    collect(seed, target);
}

void BackdropLists::collect(uint32_t seed, const void *target) {
    std::erase_if(renderLayers_, [](const auto &entry) { return entry.second.layer.expired(); });
    removeExpired(states_);
    for (const auto &element : states_) {
        const auto state = element.lock();
        if (!state) {
            continue;
        }
        if (!state->empty && state->group && state->group->updateSeed == 0) {
            state->group->collectSeed = seed;
        }
        std::erase_if(state->subStates, [seed](const auto &subState) { return subState.seed != seed; });
    }
    removeExpired(groups_);
    for (const auto &element : groups_) {
        const auto group = element.lock();
        if (!group || group->collectSeed == seed || group->updateSeed != 0 || !group->buffer) {
            continue;
        }
        if (!target || group->buffer->target == target) {
            group->buffer.reset();
            group->items.clear();
        }
    }
}

size_t BackdropLists::stateCount() const {
    return std::count_if(states_.begin(), states_.end(), [](const auto &element) {
        return !element.expired();
    });
}

size_t BackdropLists::groupCount() const {
    return std::count_if(groups_.begin(), groups_.end(), [](const auto &element) {
        return !element.expired();
    });
}

std::vector<std::shared_ptr<BackdropGroup>> BackdropLists::groups() const {
    std::vector<std::shared_ptr<BackdropGroup>> result;
    result.reserve(groups_.size());
    for (const auto &element : groups_) {
        if (auto group = element.lock()) {
            result.push_back(std::move(group));
        }
    }
    return result;
}

} // namespace ipr::rendering
