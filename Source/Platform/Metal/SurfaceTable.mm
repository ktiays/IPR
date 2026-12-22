//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/SurfaceTable.h"
#include "Metal/PixelFormat.h"
#include <CoreFoundation/CoreFoundation.h>
#include <algorithm>

namespace ipr::metal {

namespace {

ipr::TextureUsage coreUsage(MTLTextureUsage usage) {
    ipr::TextureUsage result = ipr::TextureUsage::Unknown;
    if (usage & MTLTextureUsageShaderRead) {
        result = result | ipr::TextureUsage::ShaderRead;
    }
    if (usage & MTLTextureUsageShaderWrite) {
        result = result | ipr::TextureUsage::ShaderWrite;
    }
    if (usage & MTLTextureUsageRenderTarget) {
        result = result | ipr::TextureUsage::RenderTarget;
    }
    return result;
}

} // namespace

rendering::SurfaceRef SurfaceTable::add(
    id<MTLTexture> texture,
    size_t requestedWidth,
    size_t requestedHeight,
    rendering::SurfaceLifetime lifetime
) {
    rendering::SurfaceDescription description;
    description.requestedWidth = requestedWidth;
    description.requestedHeight = requestedHeight;
    description.allocatedWidth = texture.width;
    description.allocatedHeight = texture.height;
    description.format = corePixelFormat(texture.pixelFormat);
    description.backendFormat = static_cast<uint64_t>(texture.pixelFormat);
    description.usage = coreUsage(texture.usage);
    description.mipmapLevelCount = static_cast<uint32_t>(texture.mipmapLevelCount);
    description.lifetime = lifetime;
    if (id<MTLTexture> root = texture.parentTexture) {
        while (root.parentTexture) {
            root = root.parentTexture;
        }
        description.resource = (__bridge const void *)root;
    }
    std::shared_ptr<void> native(const_cast<void *>(CFBridgingRetain(texture)), [](void *object) {
        CFRelease(object);
    });
    return registry_.add(description, std::move(native));
}

rendering::SurfaceRef SurfaceTable::surface(id<MTLTexture> texture) {
    if (!texture) {
        return nullptr;
    }
    const void *key = (__bridge const void *)texture;
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = byTexture_.find(key);
    if (found != byTexture_.end()) {
        if (rendering::SurfaceRef existing = found->second.lock()) {
            return existing;
        }
    }
    rendering::SurfaceRef result = add(texture, texture.width, texture.height, rendering::SurfaceLifetime::external);
    byTexture_[key] = result;
    pruneIfLarge();
    return result;
}

void SurfaceTable::pruneIfLarge() {
    // A table that never ends a frame (`fallback`) still forgets surfaces that have gone.
    if (byTexture_.size() < pruneThreshold_) {
        return;
    }
    for (auto entry = byTexture_.begin(); entry != byTexture_.end();) {
        if (entry->second.expired()) {
            entry = byTexture_.erase(entry);
        } else {
            ++entry;
        }
    }
    pruneThreshold_ = std::max<size_t>(1024, byTexture_.size() * 2);
}

rendering::SurfaceRef SurfaceTable::checkOut(id<MTLTexture> texture, size_t requestedWidth, size_t requestedHeight) {
    if (!texture) {
        return nullptr;
    }
    const void *key = (__bridge const void *)texture;
    std::lock_guard<std::mutex> lock(mutex_);
    rendering::SurfaceRef result = add(texture, requestedWidth, requestedHeight, rendering::SurfaceLifetime::frame);
    byTexture_[key] = result;
    checkedOut_[key] = result;
    pruneIfLarge();
    return result;
}

void SurfaceTable::checkIn(id<MTLTexture> texture) {
    if (!texture) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    checkedOut_.erase((__bridge const void *)texture);
}

void SurfaceTable::setLifetime(id<MTLTexture> texture, rendering::SurfaceLifetime lifetime) {
    if (!texture) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const void *key = (__bridge const void *)texture;
    const auto found = byTexture_.find(key);
    if (found == byTexture_.end()) {
        return;
    }
    if (rendering::SurfaceRef surface = found->second.lock()) {
        registry_.setLifetime(surface, lifetime);
    }
    if (lifetime == rendering::SurfaceLifetime::persistent) {
        checkedOut_.erase(key);
    }
}

size_t SurfaceTable::endFrame() {
    std::lock_guard<std::mutex> lock(mutex_);
    checkedOut_.clear();
    for (auto entry = byTexture_.begin(); entry != byTexture_.end();) {
        if (entry->second.expired()) {
            entry = byTexture_.erase(entry);
        } else {
            ++entry;
        }
    }
    return registry_.endFrame();
}

SurfaceTable &SurfaceTable::fallback() {
    static SurfaceTable *table = new SurfaceTable();
    return *table;
}

} // namespace ipr::metal
