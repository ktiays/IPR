//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Metal/Metal.h>
#include "Rendering/SurfaceRegistry.h"
#include <mutex>
#include <unordered_map>

namespace ipr::metal {

/// The Metal side of Core's surface identities: registers textures with the renderer's
/// `rendering::SurfaceRegistry` and resolves a surface back to its texture. A surface keeps its texture
/// alive while it is referenced, as a strong texture reference did before identities existed.
class SurfaceTable {
public:
    SurfaceTable() = default;
    SurfaceTable(const SurfaceTable &) = delete;
    SurfaceTable &operator=(const SurfaceTable &) = delete;

    /// The surface of `texture`: the one already registered for it while that is referenced,
    /// otherwise a new external surface. Null for nil.
    rendering::SurfaceRef surface(id<MTLTexture> texture);
    /// A new frame surface for a pooled texture checked out for `requestedWidth` × `requestedHeight`
    /// texels. The table holds it until the texture is checked in or the frame ends, so later
    /// `surface` lookups of the texture find it. Null for nil.
    rendering::SurfaceRef checkOut(id<MTLTexture> texture, size_t requestedWidth, size_t requestedHeight);
    /// The texture went back to the pool: the table stops holding its surface.
    void checkIn(id<MTLTexture> texture);
    /// A cache took `texture` out of the pool (persistent) or gave it back (frame).
    void setLifetime(id<MTLTexture> texture, rendering::SurfaceLifetime lifetime);
    rendering::SurfaceRegistry &registry() { return registry_; }
    /// Ends a frame: stops holding checked-out surfaces, forgets textures whose surfaces have gone,
    /// and returns the frame surfaces still referenced.
    size_t endFrame();

    /// The table of contexts that belong to no renderer.
    static SurfaceTable &fallback();

private:
    rendering::SurfaceRef add(id<MTLTexture> texture, size_t requestedWidth, size_t requestedHeight, rendering::SurfaceLifetime lifetime);
    void pruneIfLarge();

    rendering::SurfaceRegistry registry_;
    std::mutex mutex_;
    std::unordered_map<const void *, std::weak_ptr<const rendering::Surface>> byTexture_;
    std::unordered_map<const void *, rendering::SurfaceRef> checkedOut_;
    size_t pruneThreshold_ = 1024;
};

/// The texture of `surface`; nil for no surface.
inline id<MTLTexture> texture(const rendering::SurfaceRef &surface) {
    return surface ? (__bridge id<MTLTexture>)surface->backendObject() : nil;
}

} // namespace ipr::metal
