//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/TexturePool.h"

namespace ipr::webgl {

using rendering::TexturePoolKey;

namespace {

constexpr unsigned kUnsupportedFormat = 1;
constexpr unsigned kUnsupportedRendering = 2;

TexturePoolKey textureKey(const Texture &texture) {
    return {texture.width(), texture.height(), static_cast<uint64_t>(texture.format()), static_cast<uint64_t>(texture.usage()),
        texture.mipLevelCount() > 1, false};
}

} // namespace

uint8_t creationUsage(TextureFormat format, TextureUsage usage, const DeviceCapabilities &capabilities) {
    (void)usage;
    uint8_t result = kTextureUsageSampled | kTextureUsageCopySource | kTextureUsageCopyDestination;
    // A format the context cannot render into is still sampled and uploaded into; it is no copy source,
    // as copies read through a framebuffer.
    if (isRenderable(format, capabilities)) {
        result |= kTextureUsageRenderAttachment;
    } else {
        result &= static_cast<uint8_t>(~kTextureUsageCopySource);
    }
    return result;
}

TexturePool::TexturePool(const DeviceCapabilities &capabilities) : capabilities_(capabilities) {}

std::shared_ptr<Texture> TexturePool::acquireTexture(size_t width, size_t height, TextureDescriptor descriptor, TexturePoolFlags flags) {
    const TextureFormat format = textureFormat(descriptor.pixelFormat, capabilities_);
    if (format == TextureFormat::Undefined) {
        if (unsupported_.shouldReport(static_cast<uint64_t>(descriptor.pixelFormat), kUnsupportedFormat)) {
            IPR_REPORT_ERROR("WebGL", "WebGL 2 has no texture format for Core format ", static_cast<int>(descriptor.pixelFormat));
        }
        return nullptr;
    }
    return acquireTexture(width, height, format, descriptor.usage, flags);
}

std::shared_ptr<Texture> TexturePool::acquireTexture(
    size_t width,
    size_t height,
    TextureFormat format,
    TextureUsage usage,
    TexturePoolFlags flags
) {
    if (format == TextureFormat::Undefined) {
        return nullptr;
    }
    const bool rendersInto = (static_cast<uint8_t>(usage) & static_cast<uint8_t>(TextureUsage::RenderTarget)) != 0;
    if (rendersInto && !isRenderable(format, capabilities_)) {
        if (unsupported_.shouldReport(static_cast<uint64_t>(format), kUnsupportedRendering)) {
            IPR_REPORT_ERROR("WebGL", "the context cannot render into texture format ", static_cast<int>(format),
                " (EXT_color_buffer_float is missing)");
        }
        return nullptr;
    }
    if (width > capabilities_.maxTextureDimension2D || height > capabilities_.maxTextureDimension2D) {
        IPR_REPORT_ERROR("WebGL", "a ", width, " x ", height, " texture exceeds the context's limit of ", capabilities_.maxTextureDimension2D);
        return nullptr;
    }
    const uint8_t native = creationUsage(format, usage, capabilities_);
    return textures_.acquire(
        {width, height, static_cast<uint64_t>(format), static_cast<uint64_t>(native), flags.mipmapped, false},
        [flags](const TexturePoolKey &key) {
            Texture::Descriptor descriptor;
            descriptor.width = static_cast<uint32_t>(key.width);
            descriptor.height = static_cast<uint32_t>(key.height);
            descriptor.format = static_cast<TextureFormat>(key.format);
            descriptor.usage = static_cast<uint8_t>(key.usage);
            descriptor.mipLevelCount = flags.mipmapped ? mipLevelCount(descriptor.width, descriptor.height) : 1;
            return Texture::create(descriptor);
        },
        [](const std::shared_ptr<Texture> &texture) { return texture->allocatedBytes(); },
        flags.exactSize,
        flags.exactDimensions
    );
}

bool TexturePool::releaseTexture(const std::shared_ptr<Texture> &texture) {
    return texture && textures_.release(textureKey(*texture), texture);
}

bool TexturePool::removeTextureForPersistentUse(const std::shared_ptr<Texture> &texture) {
    return texture && textures_.removeForPersistentUse(textureKey(*texture), texture);
}

bool TexturePool::returnTextureFromPersistentUse(const std::shared_ptr<Texture> &texture) {
    return texture && textures_.returnFromPersistentUse(textureKey(*texture), texture, texture->allocatedBytes());
}

TexturePool::EndFrameStatistics TexturePool::endFrame(uint64_t idleReserveBytes) {
    auto statistics = textures_.endFrame(idleReserveBytes);
    return {statistics.evictedTextures, statistics.evictedBytes, statistics.idleBytes};
}

void TexturePool::purge() {
    textures_.purge();
}

void TexturePool::setFrameMetrics(std::shared_ptr<FrameMetrics> metrics) {
    textures_.setFrameMetrics(std::move(metrics));
}

void TexturePool::setByteBudget(uint64_t bytes) {
    textures_.setByteBudget(bytes);
}

} // namespace ipr::webgl
