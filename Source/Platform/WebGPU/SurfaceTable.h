//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SurfaceRegistry.h"
#include "WebGPU/Texture.h"
#include <memory>
#include <mutex>
#include <unordered_map>

namespace ipr::webgpu {

/// The WebGPU side of Core's surface identities, as `metal::SurfaceTable` is Metal's: registers
/// textures with the renderer's `rendering::SurfaceRegistry` and keeps one surface per texture while it
/// is referenced. A surface keeps its texture alive. Pooled textures are frame surfaces with the
/// extent they were requested at; textures a cache keeps are persistent; everything else (the
/// surface's current texture, atlases, standalone textures) is external.
class SurfaceTable {
public:
    SurfaceTable() = default;
    SurfaceTable(const SurfaceTable &) = delete;
    SurfaceTable &operator=(const SurfaceTable &) = delete;

    /// The surface of `texture`: the one already registered while it is referenced, otherwise a new
    /// external surface. Null for null.
    rendering::SurfaceRef surface(const std::shared_ptr<Texture> &texture);
    /// A new frame surface for a pooled texture checked out for `requestedWidth` × `requestedHeight`
    /// texels. The table holds it until the texture is checked in or the frame ends.
    rendering::SurfaceRef checkOut(const std::shared_ptr<Texture> &texture, size_t requestedWidth, size_t requestedHeight);
    /// The texture went back to the pool: the table stops holding its surface.
    void checkIn(const Texture *texture);
    /// A cache took `texture` out of the pool (persistent) or gave it back (frame).
    void setLifetime(const Texture *texture, rendering::SurfaceLifetime lifetime);
    rendering::SurfaceRegistry &registry() { return registry_; }
    /// Ends a frame: stops holding checked-out surfaces, forgets textures whose surfaces have gone,
    /// and returns the frame surfaces still referenced.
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
    std::mutex mutex_;
    std::unordered_map<const Texture *, std::weak_ptr<const rendering::Surface>> byTexture_;
    std::unordered_map<const Texture *, rendering::SurfaceRef> checkedOut_;
    size_t pruneThreshold_ = 1024;
};

} // namespace ipr::webgpu
