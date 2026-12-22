//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/SurfaceTable.h"
#include "WebGPU/PixelFormat.h"
#include <algorithm>

namespace ipr::webgpu {

rendering::SurfaceRef SurfaceTable::add(
    const std::shared_ptr<Texture> &texture,
    size_t requestedWidth,
    size_t requestedHeight,
    rendering::SurfaceLifetime lifetime
) {
    rendering::SurfaceDescription description;
    description.requestedWidth = requestedWidth;
    description.requestedHeight = requestedHeight;
    description.allocatedWidth = texture->width();
    description.allocatedHeight = texture->height();
    description.format = corePixelFormat(texture->format());
    description.backendFormat = static_cast<uint64_t>(texture->format());
    description.usage = coreUsage(texture->usage());
    description.mipmapLevelCount = texture->mipLevelCount();
    description.lifetime = lifetime;
    // The surface's object is the texture itself, so its resource identity is the texture's address.
    return registry_.add(description, std::static_pointer_cast<void>(texture));
}

rendering::SurfaceRef SurfaceTable::surface(const std::shared_ptr<Texture> &texture) {
    if (!texture) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = byTexture_.find(texture.get());
    if (found != byTexture_.end()) {
        if (rendering::SurfaceRef existing = found->second.lock()) {
            return existing;
        }
    }
    rendering::SurfaceRef result = add(texture, texture->width(), texture->height(), rendering::SurfaceLifetime::external);
    byTexture_[texture.get()] = result;
    pruneIfLarge();
    return result;
}

rendering::SurfaceRef SurfaceTable::checkOut(const std::shared_ptr<Texture> &texture, size_t requestedWidth, size_t requestedHeight) {
    if (!texture) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    rendering::SurfaceRef result = add(texture, requestedWidth, requestedHeight, rendering::SurfaceLifetime::frame);
    byTexture_[texture.get()] = result;
    checkedOut_[texture.get()] = result;
    pruneIfLarge();
    return result;
}

void SurfaceTable::checkIn(const Texture *texture) {
    if (!texture) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    checkedOut_.erase(texture);
}

void SurfaceTable::setLifetime(const Texture *texture, rendering::SurfaceLifetime lifetime) {
    if (!texture) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = byTexture_.find(texture);
    if (found == byTexture_.end()) {
        return;
    }
    if (rendering::SurfaceRef surface = found->second.lock()) {
        registry_.setLifetime(surface, lifetime);
    }
    if (lifetime == rendering::SurfaceLifetime::persistent) {
        checkedOut_.erase(texture);
    }
}

size_t SurfaceTable::endFrame() {
    std::lock_guard<std::mutex> lock(mutex_);
    checkedOut_.clear();
    std::erase_if(byTexture_, [](const auto &entry) { return entry.second.expired(); });
    return registry_.endFrame();
}

void SurfaceTable::pruneIfLarge() {
    if (byTexture_.size() < pruneThreshold_) {
        return;
    }
    std::erase_if(byTexture_, [](const auto &entry) { return entry.second.expired(); });
    pruneThreshold_ = std::max<size_t>(1024, byTexture_.size() * 2);
}

} // namespace ipr::webgpu
