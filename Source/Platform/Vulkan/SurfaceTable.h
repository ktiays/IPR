//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SurfaceRegistry.h"
#include "Vulkan/Image.h"
#include <memory>
#include <mutex>
#include <unordered_map>

namespace ipr::vulkan {

/// Registers `Image` objects with Core's `rendering::SurfaceRegistry` and keeps one surface per
/// `Image` while referenced, using `image->root()` as the hazard identity so subset views alias
/// their root image.
class SurfaceTable {
public:
    SurfaceTable() = default;
    SurfaceTable(const SurfaceTable &) = delete;
    SurfaceTable &operator=(const SurfaceTable &) = delete;

    /// Returns the existing surface for `image` while referenced, or registers a new external surface.
    rendering::SurfaceRef surface(const std::shared_ptr<Image> &image);
    /// Registers a new frame surface for a pooled `image` checked out at `requestedWidth` x `requestedHeight`.
    rendering::SurfaceRef checkOut(
        const std::shared_ptr<Image> &image,
        size_t requestedWidth,
        size_t requestedHeight
    );
    /// Drops the table's checkout hold when `image` returns to the pool.
    void checkIn(const Image *image);
    /// Updates the lifetime of `image`'s surface (e.g. persistent cache retention or return).
    void setLifetime(const Image *image, rendering::SurfaceLifetime lifetime);
    rendering::SurfaceRegistry &registry() { return registry_; }
    const rendering::SurfaceRegistry &registry() const { return registry_; }
    /// Releases checked-out holds, prunes expired entries, and returns live frame surface count.
    size_t endFrame();

private:
    rendering::SurfaceRef add(
        const std::shared_ptr<Image> &image,
        size_t requestedWidth,
        size_t requestedHeight,
        rendering::SurfaceLifetime lifetime
    );
    void pruneIfLarge();

    rendering::SurfaceRegistry registry_;
    std::mutex mutex_;
    std::unordered_map<const Image *, std::weak_ptr<const rendering::Surface>> byImage_;
    std::unordered_map<const Image *, rendering::SurfaceRef> checkedOut_;
    size_t pruneThreshold_ = 1024;
};

inline Image *image(const rendering::SurfaceRef &surface) {
    if (!surface || !surface->backendObject()) {
        return nullptr;
    }
    return static_cast<std::shared_ptr<Image> *>(surface->backendObject())->get();
}

inline std::shared_ptr<Image> sharedImage(const rendering::SurfaceRef &surface) {
    if (!surface || !surface->backendObject()) {
        return nullptr;
    }
    return *static_cast<std::shared_ptr<Image> *>(surface->backendObject());
}

} // namespace ipr::vulkan
