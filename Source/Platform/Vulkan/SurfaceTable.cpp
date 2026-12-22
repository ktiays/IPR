//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/SurfaceTable.h"
#include "Vulkan/PixelFormat.h"
#include <algorithm>

namespace ipr::vulkan {

namespace {

std::shared_ptr<void> eraseType(const std::shared_ptr<Image> &image) {
    return std::make_shared<std::shared_ptr<Image>>(image);
}

} // namespace

rendering::SurfaceRef SurfaceTable::add(
    const std::shared_ptr<Image> &image,
    size_t requestedWidth,
    size_t requestedHeight,
    rendering::SurfaceLifetime lifetime
) {
    rendering::SurfaceDescription description;
    description.requestedWidth = requestedWidth;
    description.requestedHeight = requestedHeight;
    description.allocatedWidth = image->width();
    description.allocatedHeight = image->height();
    description.format = corePixelFormat(image->format());
    description.backendFormat = static_cast<uint64_t>(image->format());
    description.usage = coreUsage(image->usage());
    description.mipmapLevelCount = image->mipLevelCount();
    description.lifetime = lifetime;
    description.resource = image->root();
    return registry_.add(description, eraseType(image));
}

rendering::SurfaceRef SurfaceTable::surface(const std::shared_ptr<Image> &image) {
    if (!image) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = byImage_.find(image.get());
    if (found != byImage_.end()) {
        if (rendering::SurfaceRef existing = found->second.lock()) {
            return existing;
        }
    }
    rendering::SurfaceRef result = add(image, image->width(), image->height(), rendering::SurfaceLifetime::external);
    byImage_[image.get()] = result;
    pruneIfLarge();
    return result;
}

rendering::SurfaceRef SurfaceTable::checkOut(
    const std::shared_ptr<Image> &image,
    size_t requestedWidth,
    size_t requestedHeight
) {
    if (!image) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    rendering::SurfaceRef result = add(image, requestedWidth, requestedHeight, rendering::SurfaceLifetime::frame);
    byImage_[image.get()] = result;
    checkedOut_[image.get()] = result;
    pruneIfLarge();
    return result;
}

void SurfaceTable::checkIn(const Image *object) {
    if (!object) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    checkedOut_.erase(object);
}

void SurfaceTable::setLifetime(const Image *object, rendering::SurfaceLifetime lifetime) {
    if (!object) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = byImage_.find(object);
    if (found == byImage_.end()) {
        return;
    }
    if (rendering::SurfaceRef existing = found->second.lock()) {
        registry_.setLifetime(existing, lifetime);
    }
    if (lifetime == rendering::SurfaceLifetime::persistent) {
        checkedOut_.erase(object);
    }
}

size_t SurfaceTable::endFrame() {
    std::lock_guard<std::mutex> lock(mutex_);
    checkedOut_.clear();
    std::erase_if(byImage_, [](const auto &entry) { return entry.second.expired(); });
    return registry_.endFrame();
}

void SurfaceTable::pruneIfLarge() {
    if (byImage_.size() < pruneThreshold_) {
        return;
    }
    std::erase_if(byImage_, [](const auto &entry) { return entry.second.expired(); });
    pruneThreshold_ = std::max<size_t>(1024, byImage_.size() * 2);
}

} // namespace ipr::vulkan
