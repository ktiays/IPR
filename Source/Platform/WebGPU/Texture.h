//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SurfaceRegistry.h"
#include "WebGPU/Handle.h"
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace ipr::webgpu {

/// The native object a WebGPU surface stands for (`rendering::Surface::backendObject`): one texture,
/// with the views passes need. Its address is the surface's resource identity, so every surface
/// registered for one texture aliases.
class Texture : public std::enable_shared_from_this<Texture> {
public:
    struct Descriptor {
        uint32_t width = 0;
        uint32_t height = 0;
        WGPUTextureFormat format = WGPUTextureFormat_Undefined;
        WGPUTextureUsage usage = WGPUTextureUsage_None;
        uint32_t mipLevelCount = 1;
        const char *label = nullptr;
    };

    /// A new texture, or null (the device reports the validation error).
    static std::shared_ptr<Texture> create(WGPUDevice device, const Descriptor &descriptor);
    /// Wraps a texture someone else created (a surface's current texture), adding a reference.
    static std::shared_ptr<Texture> wrap(WGPUTexture texture);
    /// The first `levelCount` levels of `source` as a texture of their own, sharing its storage (Metal's
    /// texture view of a level range): sampled through `view`, a level of detail past the last reads the
    /// last. Null when `source` has fewer levels. `source` keeps its own identity.
    static std::shared_ptr<Texture> leadingLevels(const std::shared_ptr<Texture> &source, uint32_t levelCount);

    Texture(const Texture &) = delete;
    Texture &operator=(const Texture &) = delete;

    /// Monotonic identifier unique to this texture view configuration; reserved values `< 16` name
    /// static internal views owned outside `Texture`.
    uint64_t id() const { return id_; }
    WGPUTexture texture() const { return texture_.get(); }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    WGPUTextureFormat format() const { return format_; }
    /// The usages the texture was created with; a transition to any other is a defect.
    WGPUTextureUsage usage() const { return usage_; }
    uint32_t mipLevelCount() const { return mipLevelCount_; }
    /// The texels of every level.
    uint64_t allocatedBytes() const;

    /// A view of every level (of a `leadingLevels` texture, of its levels), for sampling.
    WGPUTextureView view();
    /// A view of one level: a render attachment, or one step of mipmap generation.
    WGPUTextureView levelView(uint32_t level);

private:
    Texture();
    explicit Texture(uint64_t id);
    WGPUTextureView leadingLevelsView(uint32_t levelCount);

    uint64_t id_ = 0;
    std::shared_ptr<Texture> source_;
    TextureHandle texture_;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    WGPUTextureFormat format_ = WGPUTextureFormat_Undefined;
    WGPUTextureUsage usage_ = WGPUTextureUsage_None;
    uint32_t mipLevelCount_ = 1;
    std::mutex viewsMutex_;
    TextureViewHandle view_;
    std::vector<TextureViewHandle> levelViews_;
    std::vector<TextureViewHandle> leadingViews_;
};

/// The texture a surface stands for; null for no surface.
inline Texture *texture(const rendering::SurfaceRef &surface) {
    return surface ? static_cast<Texture *>(surface->backendObject()) : nullptr;
}

/// The owning `shared_ptr<Texture>` a surface stands for (never aliasing the `Surface` itself, so
/// returning a pooled texture from persistent use cannot chain `Surface` lifetimes across frames).
inline std::shared_ptr<Texture> sharedTexture(const rendering::SurfaceRef &surface) {
    Texture *object = texture(surface);
    return object ? object->shared_from_this() : nullptr;
}

/// The number of levels of a full mipmap chain for a `width` × `height` texture.
uint32_t mipLevelCount(uint32_t width, uint32_t height);

} // namespace ipr::webgpu
