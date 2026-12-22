//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/SurfaceRegistry.h"

namespace ipr::rendering {

struct Surface::State {
    struct Slot {
        uint32_t generation = 0;
        std::weak_ptr<Surface> surface;
        SurfaceLifetime lifetime = SurfaceLifetime::external;
        bool live = false;
        bool withdrawn = false;
    };

    mutable std::mutex mutex;
    std::vector<Slot> slots;
    std::vector<uint32_t> freeIndices;
};

Surface::Surface(SurfaceID id, const SurfaceDescription &description, std::shared_ptr<void> backendObject, std::weak_ptr<State> state)
    : id_(id), description_(description), backendObject_(std::move(backendObject)), state_(std::move(state)) {}

Surface::~Surface() {
    const std::shared_ptr<State> state = state_.lock();
    if (!state) {
        return;
    }
    std::lock_guard<std::mutex> lock(state->mutex);
    if (id_.index >= state->slots.size()) {
        return;
    }
    State::Slot &slot = state->slots[id_.index];
    if (slot.generation != id_.generation || !slot.live) {
        return;
    }
    slot.live = false;
    slot.withdrawn = false;
    slot.surface.reset();
    state->freeIndices.push_back(id_.index);
}

SurfaceRegistry::SurfaceRegistry() : state_(std::make_shared<Surface::State>()) {}

SurfaceRegistry::~SurfaceRegistry() = default;

SurfaceRef SurfaceRegistry::add(const SurfaceDescription &description, std::shared_ptr<void> backendObject) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    uint32_t index = 0;
    if (!state_->freeIndices.empty()) {
        index = state_->freeIndices.back();
        state_->freeIndices.pop_back();
    } else {
        index = static_cast<uint32_t>(state_->slots.size());
        state_->slots.emplace_back();
    }
    Surface::State::Slot &slot = state_->slots[index];
    slot.generation += 1;
    if (slot.generation == 0) {
        slot.generation = 1;
    }
    const SurfaceID id = {index, slot.generation};
    std::shared_ptr<Surface> surface(new Surface(id, description, std::move(backendObject), state_));
    slot.surface = surface;
    slot.lifetime = description.lifetime;
    slot.live = true;
    slot.withdrawn = false;
    return surface;
}

SurfaceRef SurfaceRegistry::find(SurfaceID id) const {
    if (!id.isValid()) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (id.index >= state_->slots.size()) {
        return nullptr;
    }
    const Surface::State::Slot &slot = state_->slots[id.index];
    if (!slot.live || slot.withdrawn || slot.generation != id.generation) {
        return nullptr;
    }
    return slot.surface.lock();
}

void SurfaceRegistry::setLifetime(const SurfaceRef &surface, SurfaceLifetime lifetime) {
    if (!surface) {
        return;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    const SurfaceID id = surface->id();
    if (id.index >= state_->slots.size()) {
        return;
    }
    Surface::State::Slot &slot = state_->slots[id.index];
    if (slot.live && slot.generation == id.generation) {
        slot.lifetime = lifetime;
        // The registry is the surface's only writer, on the renderer's thread.
        const_cast<Surface &>(*surface).description_.lifetime = lifetime;
    }
}

void SurfaceRegistry::remove(SurfaceID id) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (id.index >= state_->slots.size()) {
        return;
    }
    Surface::State::Slot &slot = state_->slots[id.index];
    if (slot.live && slot.generation == id.generation) {
        slot.withdrawn = true;
    }
}

size_t SurfaceRegistry::liveCount() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    size_t count = 0;
    for (const auto &slot : state_->slots) {
        count += slot.live ? 1 : 0;
    }
    return count;
}

size_t SurfaceRegistry::liveCount(SurfaceLifetime lifetime) const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    size_t count = 0;
    for (const auto &slot : state_->slots) {
        count += slot.live && slot.lifetime == lifetime ? 1 : 0;
    }
    return count;
}

size_t SurfaceRegistry::endFrame() const {
    return liveCount(SurfaceLifetime::frame);
}

} // namespace ipr::rendering
