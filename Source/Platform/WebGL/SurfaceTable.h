//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SurfaceRegistry.h"
#include "WebGL/Texture.h"
#include <memory>
#include <unordered_map>

namespace ipr::webgl {

/// The WebGL side of Core's surface identities, as `webgpu::SurfaceTable`: registers textures with the
/// renderer's `rendering::SurfaceRegistry` and keeps one surface per texture while it is referenced. A
/// surface keeps its texture alive. Pooled textures are frame surfaces with the extent they were requested
/// at; textures a cache keeps are persistent; everything else (the drawing buffer, atlases, standalone
/// textures) is external. A WebGL context belongs to one thread, so the table takes no lock.
class SurfaceTable {
public:
    SurfaceTable() = default;
    SurfaceTable(const SurfaceTable &) = delete;
    SurfaceTable &operator=(const SurfaceTable &) = delete;

    rendering::SurfaceRef surface(const std::shared_ptr<Texture> &texture);
    rendering::SurfaceRef checkOut(const std::shared_ptr<Texture> &texture, size_t requestedWidth, size_t requestedHeight);
    void checkIn(const Texture *texture);
    void setLifetime(const Texture *texture, rendering::SurfaceLifetime lifetime);
    rendering::SurfaceRegistry &registry() { return registry_; }
    size_t endFrame();

private:
    rendering::SurfaceRef add(
        const std::shared_ptr<Texture> &texture,
        size_t requestedWidth,
        size_t requestedHeight,
        rendering::SurfaceLifetime lifetime
    );
    void pruneIfLarge();

    rendering::SurfaceRegistry registry_;
    std::unordered_map<const Texture *, std::weak_ptr<const rendering::Surface>> byTexture_;
    std::unordered_map<const Texture *, rendering::SurfaceRef> checkedOut_;
    size_t pruneThreshold_ = 1024;
};

} // namespace ipr::webgl
