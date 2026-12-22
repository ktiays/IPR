//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/Texture.h"
#include "Diagnostics/Diagnostics.h"
#include "WebGL/StateCache.h"
#include <algorithm>
#include <atomic>

namespace ipr::webgl {

namespace {

/// The unit textures are bound to for creation and uploads, never one a draw samples from first.
constexpr uint32_t kUploadUnit = kTextureUnitCount - 1;

uint64_t nextBaseTextureId() {
    static std::atomic<uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed) << 8;
}

void bindForUpload(GLuint texture) {
    if (StateCache *state = StateCache::current()) {
        state->bindTexture(kUploadUnit, texture);
        state->activeTexture(kUploadUnit);
    } else {
        glActiveTexture(GL_TEXTURE0 + kUploadUnit);
        glBindTexture(GL_TEXTURE_2D, texture);
    }
}

} // namespace

Texture::Texture() : id_(nextBaseTextureId()) {}

Texture::Texture(uint64_t id) : id_(id) {}

Texture::~Texture() {
    StateCache *state = StateCache::current();
    for (GLuint framebuffer : framebuffers_) {
        if (framebuffer) {
            if (state) {
                state->forgetFramebuffer(framebuffer);
            }
            glDeleteFramebuffers(1, &framebuffer);
        }
    }
    if (texture_ && !source_) {
        if (state) {
            state->forgetTexture(texture_);
        }
        glDeleteTextures(1, &texture_);
    }
}

uint32_t mipLevelCount(uint32_t width, uint32_t height) {
    uint32_t size = std::max(width, height);
    uint32_t levels = 1;
    while (size > 1) {
        size /= 2;
        ++levels;
    }
    return levels;
}

std::shared_ptr<Texture> Texture::create(const Descriptor &descriptor) {
    if (descriptor.width == 0 || descriptor.height == 0 || descriptor.format == TextureFormat::Undefined || descriptor.mipLevelCount == 0) {
        return nullptr;
    }
    std::shared_ptr<Texture> result(new Texture());
    glGenTextures(1, &result->texture_);
    if (!result->texture_) {
        IPR_REPORT_ERROR("WebGL", "could not create a ", descriptor.width, " x ", descriptor.height, " texture");
        return nullptr;
    }
    bindForUpload(result->texture_);
    glTexStorage2D(
        GL_TEXTURE_2D,
        static_cast<GLsizei>(descriptor.mipLevelCount),
        internalFormat(descriptor.format),
        static_cast<GLsizei>(descriptor.width),
        static_cast<GLsizei>(descriptor.height)
    );
    // Sampler objects set filtering and addressing; the texture's own state matters only to `texelFetch`
    // of an unfilterable format, which needs nearest filtering to be complete.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    result->width_ = descriptor.width;
    result->height_ = descriptor.height;
    result->format_ = descriptor.format;
    result->usage_ = descriptor.usage;
    result->mipLevelCount_ = descriptor.mipLevelCount;
    result->baseLevel_ = 0;
    result->maxLevel_ = 1000;
    result->framebuffers_.assign(descriptor.mipLevelCount, 0);
    return result;
}

std::shared_ptr<Texture> Texture::defaultFramebuffer(uint32_t width, uint32_t height, TextureFormat format) {
    if (width == 0 || height == 0) {
        return nullptr;
    }
    std::shared_ptr<Texture> result(new Texture());
    result->defaultFramebuffer_ = true;
    result->width_ = width;
    result->height_ = height;
    result->format_ = format;
    result->usage_ = kTextureUsageRenderAttachment | kTextureUsageCopyDestination;
    result->mipLevelCount_ = 1;
    return result;
}

std::shared_ptr<Texture> Texture::leadingLevels(const std::shared_ptr<Texture> &source, uint32_t levelCount) {
    if (!source || levelCount == 0 || levelCount > source->mipLevelCount_) {
        return nullptr;
    }
    if (levelCount == source->mipLevelCount_) {
        return source;
    }
    const std::shared_ptr<Texture> root = source->source_ ? source->source_ : source;
    const uint64_t id = (root->id_ & ~uint64_t{0xff}) | static_cast<uint64_t>(levelCount & 0xff);
    std::shared_ptr<Texture> result(new Texture(id));
    result->source_ = root;
    result->texture_ = root->texture_;
    result->width_ = root->width_;
    result->height_ = root->height_;
    result->format_ = root->format_;
    result->usage_ = root->usage_;
    result->mipLevelCount_ = levelCount;
    return result;
}

uint64_t Texture::allocatedBytes() const {
    if (defaultFramebuffer_) {
        return 0;
    }
    const uint64_t texel = bytesPerTexel(format_);
    uint64_t bytes = 0;
    uint32_t width = width_;
    uint32_t height = height_;
    for (uint32_t level = 0; level < mipLevelCount_; ++level) {
        bytes += static_cast<uint64_t>(width) * height * texel;
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    return bytes;
}

void Texture::bindForSampling(uint32_t unit) {
    StateCache *state = StateCache::current();
    if (!state || defaultFramebuffer_) {
        return;
    }
    recordRead();
    state->bindTexture(unit, texture_);
    Texture *base = owner();
    if (base->mipLevelCount_ > 1 && (base->baseLevel_ != 0 || base->maxLevel_ != mipLevelCount_ - 1)) {
        state->activeTexture(unit);
        if (base->baseLevel_ != 0) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
            base->baseLevel_ = 0;
        }
        if (base->maxLevel_ != mipLevelCount_ - 1) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(mipLevelCount_ - 1));
            base->maxLevel_ = mipLevelCount_ - 1;
        }
    }
}

void Texture::setSampledLevels(uint32_t unit, uint32_t baseLevel, uint32_t maxLevel) {
    StateCache *state = StateCache::current();
    if (!state || defaultFramebuffer_) {
        return;
    }
    recordRead();
    state->bindTexture(unit, texture_);
    Texture *base = owner();
    if (base->baseLevel_ != baseLevel || base->maxLevel_ != maxLevel) {
        state->activeTexture(unit);
        if (base->baseLevel_ != baseLevel) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, static_cast<GLint>(baseLevel));
            base->baseLevel_ = baseLevel;
        }
        if (base->maxLevel_ != maxLevel) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(maxLevel));
            base->maxLevel_ = maxLevel;
        }
    }
}

GLuint Texture::framebuffer(uint32_t level) {
    if (defaultFramebuffer_) {
        return 0;
    }
    Texture *base = owner();
    if (level >= base->mipLevelCount_) {
        return 0;
    }
    GLuint &framebuffer = base->framebuffers_[level];
    if (!framebuffer) {
        glGenFramebuffers(1, &framebuffer);
        StateCache *state = StateCache::current();
        if (state) {
            state->bindDrawFramebuffer(framebuffer);
        } else {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
        }
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, base->texture_, static_cast<GLint>(level));
        #if defined(IPR_DEBUG)
        const GLenum status = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            IPR_REPORT_ERROR("WebGL", "a ", width_, " x ", height_, " texture of format ", static_cast<int>(format_), " at level ", level,
                " is not a complete framebuffer (", static_cast<unsigned>(status), ")");
        }
        #endif
    }
    return framebuffer;
}

void Texture::upload(uint32_t level, uint32_t x, uint32_t y, uint32_t width, uint32_t height, const void *bytes) {
    if (defaultFramebuffer_ || !bytes || width == 0 || height == 0) {
        return;
    }
    recordWrite();
    bindForUpload(texture_);
    glTexSubImage2D(
        GL_TEXTURE_2D,
        static_cast<GLint>(level),
        static_cast<GLint>(x),
        static_cast<GLint>(y),
        static_cast<GLsizei>(width),
        static_cast<GLsizei>(height),
        uploadFormat(format_),
        uploadType(format_),
        bytes
    );
}

void Texture::uploadBGRA8(uint32_t x, uint32_t y, uint32_t width, uint32_t height, const uint8_t *bytes) {
    if (format_ != TextureFormat::RGBA8 || !bytes) {
        return;
    }
    const size_t count = static_cast<size_t>(width) * height;
    std::vector<uint8_t> rgba(count * 4);
    swizzleBGRA8(bytes, rgba.data(), count);
    upload(0, x, y, width, height, rgba.data());
}

void Texture::recordRead() const {
    if (StateCache *state = StateCache::current()) {
        if (AuditRecord *audit = state->audit()) {
            audit->reads.push_back(owner());
        }
    }
}

void Texture::recordWrite() const {
    if (StateCache *state = StateCache::current()) {
        if (AuditRecord *audit = state->audit()) {
            audit->writes.push_back(owner());
        }
    }
}

} // namespace ipr::webgl
