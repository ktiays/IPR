//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/TextureDescriptor.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace ipr::rendering {

inline constexpr size_t kTextureAllocationGrid = 64;

/// The smallest side a pooled surface asking for `size` texels is allocated with. Mipmapped surfaces
/// are allocated at their exact size instead. The pool's best fit may hand out a larger free surface
/// (`TexturePoolStorage::acquire`), so a surface's actual extent is its `SurfaceDescription`'s.
inline size_t normalizedTextureDimension(size_t size) {
    if (size == 0) {
        return 0;
    }
    return ((size + kTextureAllocationGrid - 1) / kTextureAllocationGrid) * kTextureAllocationGrid;
}

/// Tiered pooled-surface dimension: 64-texel steps up to 512, 128 up to 2048, and 256 beyond.
/// Deterministic per request size so full and partial redraws share the same sampling grid while
/// cutting allocation churn during continuous scaling without bloating full-height damage surfaces.
inline size_t pooledTextureDimension(size_t size) {
    if (size == 0) {
        return 0;
    }
    const size_t grid = size <= 512 ? 64 : size <= 2048 ? 128 : 256;
    return ((size + grid - 1) / grid) * grid;
}

/// The identity of a surface within its registry: an index and the generation of that index, so an
/// identity whose surface has gone never resolves again. The default value is no surface.
struct SurfaceID {
    uint32_t index = 0;
    uint32_t generation = 0;

    bool isValid() const { return generation != 0; }
    bool operator==(const SurfaceID &) const = default;
};

/// How long a surface's texels stay meaningful.
enum class SurfaceLifetime {
    /// A pooled surface checked out for one frame; the pool may reissue its texture afterwards.
    frame,
    /// Held across frames by a cache or owner that took it out of the pool (raster cache entries,
    /// backdrop group buffers, the frame target, published outputs).
    persistent,
    /// A texture Core did not allocate: atlases, images, rasterizer and filter outputs.
    external,
};

/// What Core knows of a surface: the extent it asked for, the extent it was allocated with, its
/// format and usage, and its lifetime. Texture-coordinate arithmetic reads the allocated extent.
struct SurfaceDescription {
    size_t requestedWidth = 0;
    size_t requestedHeight = 0;
    size_t allocatedWidth = 0;
    size_t allocatedHeight = 0;
    /// The Core format, or `PixelFormat::Invalid` for a native format Core has no counterpart for.
    PixelFormat format = PixelFormat::Invalid;
    /// The backend's own format value, an equality key as in `TexturePoolKey`.
    uint64_t backendFormat = 0;
    TextureUsage usage = TextureUsage::Unknown;
    uint32_t mipmapLevelCount = 1;
    SurfaceLifetime lifetime = SurfaceLifetime::external;
    /// The native resource the surface's object belongs to, when the object is a view of another one
    /// (a mip level of a chain); null when the object is the resource itself. Hazards and lifetimes
    /// are tracked per resource (`Surface::resourceIdentity`, `FrameSchedule`).
    const void *resource = nullptr;
};

class SurfaceRegistry;

/// One registered surface. References keep it, and the native object the backend attached to it,
/// alive; the last reference releases both and frees its identity.
class Surface {
public:
    ~Surface();
    Surface(const Surface &) = delete;
    Surface &operator=(const Surface &) = delete;

    SurfaceID id() const { return id_; }
    const SurfaceDescription &description() const { return description_; }
    /// The backend's native object, which Core never interprets.
    void *backendObject() const { return backendObject_.get(); }
    /// The native resource the surface stands for: its object, or the resource that object views. Two
    /// surfaces with one resource identity alias: the pool reissues one texture to several surfaces of
    /// a frame, and a view shares its resource.
    const void *resourceIdentity() const { return description_.resource ? description_.resource : backendObject_.get(); }

private:
    friend class SurfaceRegistry;
    struct State;
    Surface(SurfaceID id, const SurfaceDescription &description, std::shared_ptr<void> backendObject, std::weak_ptr<State> state);

    SurfaceID id_;
    SurfaceDescription description_;
    std::shared_ptr<void> backendObject_;
    std::weak_ptr<State> state_;
};

/// A reference to a surface: what render contents and, later, frame operations carry.
using SurfaceRef = std::shared_ptr<const Surface>;

/// The surfaces of one renderer. Identities are reused only with a new generation. A surface lives
/// as long as it is referenced, as its native texture did before identities existed; the registry
/// holds no reference of its own. Safe to use from several threads: a surface's last reference may
/// be dropped on the thread that completes a frame.
class SurfaceRegistry {
public:
    SurfaceRegistry();
    ~SurfaceRegistry();
    SurfaceRegistry(const SurfaceRegistry &) = delete;
    SurfaceRegistry &operator=(const SurfaceRegistry &) = delete;

    /// Registers a surface with the backend's native object.
    SurfaceRef add(const SurfaceDescription &description, std::shared_ptr<void> backendObject);
    /// The surface of `id` while it is referenced and not removed; null otherwise.
    SurfaceRef find(SurfaceID id) const;
    /// Changes the lifetime of a referenced surface (a pooled surface a cache takes out of the pool).
    void setLifetime(const SurfaceRef &surface, SurfaceLifetime lifetime);
    /// Withdraws `id`: `find` no longer resolves it. References keep the surface itself.
    void remove(SurfaceID id);
    /// Referenced surfaces, all or of one lifetime.
    size_t liveCount() const;
    size_t liveCount(SurfaceLifetime lifetime) const;
    /// Ends a frame: returns how many frame surfaces are still referenced. They are not dropped;
    /// a reference that outlives its frame keeps reading the texture as it does today.
    size_t endFrame() const;

private:
    std::shared_ptr<Surface::State> state_;
};

} // namespace ipr::rendering
