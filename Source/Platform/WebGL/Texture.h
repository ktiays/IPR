//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SurfaceRegistry.h"
#include "WebGL/GL.h"
#include "WebGL/PixelFormat.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace ipr::webgl {

/// The native object a WebGL surface stands for (`rendering::Surface::backendObject`): one texture with
/// immutable storage (`glTexStorage2D`), and the framebuffers that render into its levels, made on first
/// use and deleted with it. Its address is the surface's
/// resource identity, so every surface registered for one texture aliases.
///
/// Every offscreen texture keeps IPR's top-left convention: logical row 0 is texture row 0, which the
/// vertex shaders reach by negating clip-space y. The canvas's drawing buffer (`defaultFramebuffer`) is
/// bottom-up and cannot be sampled; frames reach it through one flipping blit.
class Texture : public std::enable_shared_from_this<Texture> {
public:
    struct Descriptor {
        uint32_t width = 0;
        uint32_t height = 0;
        TextureFormat format = TextureFormat::Undefined;
        uint8_t usage = kTextureUsageNone;
        uint32_t mipLevelCount = 1;
    };

    /// A new texture, or null when the format or size cannot be allocated (reported).
    static std::shared_ptr<Texture> create(const Descriptor &descriptor);
    /// The canvas's drawing buffer, framebuffer 0, at `width` × `height`: a render target and copy
    /// destination that cannot be sampled.
    static std::shared_ptr<Texture> defaultFramebuffer(uint32_t width, uint32_t height, TextureFormat format);
    /// The first `levelCount` levels of `source` as a texture of their own, sharing its storage (Metal's
    /// texture view of a level range): sampled with `GL_TEXTURE_MAX_LEVEL` at its last level. Null when
    /// `source` has fewer levels. `source` keeps its own identity.
    static std::shared_ptr<Texture> leadingLevels(const std::shared_ptr<Texture> &source, uint32_t levelCount);

    ~Texture();
    Texture(const Texture &) = delete;
    Texture &operator=(const Texture &) = delete;

    /// Monotonic identifier unique to this texture and level range.
    uint64_t id() const { return id_; }
    /// The underlying storage texture: `this` for an owned texture, or the root texture for `leadingLevels`.
    Texture *owner() { return source_ ? source_.get() : this; }
    const Texture *owner() const { return source_ ? source_.get() : this; }
    /// The GL texture; 0 for the drawing buffer.
    GLuint texture() const { return texture_; }
    bool isDefaultFramebuffer() const { return defaultFramebuffer_; }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    TextureFormat format() const { return format_; }
    uint8_t usage() const { return usage_; }
    uint32_t mipLevelCount() const { return mipLevelCount_; }
    uint64_t allocatedBytes() const;

    /// Binds the texture for sampling to `unit`, its sampled level range set to this texture's levels.
    void bindForSampling(uint32_t unit);
    /// Sets the levels sampling reads (`GL_TEXTURE_BASE_LEVEL` and `GL_TEXTURE_MAX_LEVEL`), through
    /// `unit`; the mipmap and variable blur passes narrow them while they render into a later level.
    void setSampledLevels(uint32_t unit, uint32_t base, uint32_t max);
    /// The framebuffer rendering into `level`; 0 for the drawing buffer. Created on first use.
    GLuint framebuffer(uint32_t level = 0);

    /// Writes host bytes in the texture's upload format into a region of `level` now.
    void upload(uint32_t level, uint32_t x, uint32_t y, uint32_t width, uint32_t height, const void *bytes);
    /// Writes BGRA8 bytes into a region of level 0 of an RGBA8 texture now, swizzled.
    void uploadBGRA8(uint32_t x, uint32_t y, uint32_t width, uint32_t height, const uint8_t *bytes);
    /// Records a read or write of this texture's root storage when pass declaration auditing is active.
    void recordRead() const;
    void recordWrite() const;

private:
    Texture();
    explicit Texture(uint64_t id);

    uint64_t id_ = 0;
    std::shared_ptr<Texture> source_;
    GLuint texture_ = 0;
    bool defaultFramebuffer_ = false;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    TextureFormat format_ = TextureFormat::Undefined;
    uint8_t usage_ = kTextureUsageNone;
    uint32_t mipLevelCount_ = 1;
    /// The sampled level range currently set on the GL texture (the owner's).
    uint32_t baseLevel_ = 0;
    uint32_t maxLevel_ = 1000;
    std::vector<GLuint> framebuffers_;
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

} // namespace ipr::webgl
