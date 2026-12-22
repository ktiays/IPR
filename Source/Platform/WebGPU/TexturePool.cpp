//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/TexturePool.h"
#include "WebGPU/PixelFormat.h"

namespace ipr::webgpu {

using rendering::TexturePoolKey;

namespace {

constexpr unsigned kUnsupportedFormat = 1;
constexpr unsigned kUnsupportedStorage = 2;

TexturePoolKey textureKey(const Texture &texture) {
    return {texture.width(), texture.height(), static_cast<uint64_t>(texture.format()), static_cast<uint64_t>(texture.usage()),
        texture.mipLevelCount() > 1, false};
}

} // namespace

WGPUTextureUsage creationUsage(WGPUTextureFormat format, TextureUsage usage, const DeviceCapabilities &capabilities) {
    WGPUTextureUsage result =
        WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment;
    if ((static_cast<uint8_t>(usage) & static_cast<uint8_t>(TextureUsage::ShaderWrite)) != 0) {
        if (!supportsStorage(format, capabilities)) {
            return WGPUTextureUsage_None;
        }
        result |= WGPUTextureUsage_StorageBinding;
    }
    return result;
}

TexturePool::TexturePool(WGPUDevice device, const DeviceCapabilities &capabilities) : device_(device), capabilities_(capabilities) {}

std::shared_ptr<Texture> TexturePool::acquireTexture(size_t width, size_t height, TextureDescriptor descriptor, TexturePoolFlags flags) {
    const WGPUTextureFormat format = textureFormat(descriptor.pixelFormat, capabilities_);
    if (format == WGPUTextureFormat_Undefined) {
        if (unsupported_.shouldReport(static_cast<uint64_t>(descriptor.pixelFormat), kUnsupportedFormat)) {
            IPR_REPORT_ERROR("WebGPU", "the device has no texture format for Core format ", static_cast<int>(descriptor.pixelFormat));
        }
        return nullptr;
    }
    return acquireTexture(width, height, format, descriptor.usage, flags);
}

std::shared_ptr<Texture> TexturePool::acquireTexture(
    size_t width,
    size_t height,
    WGPUTextureFormat format,
    TextureUsage usage,
    TexturePoolFlags flags
) {
    const WGPUTextureUsage native = creationUsage(format, usage, capabilities_);
    if (native == WGPUTextureUsage_None) {
        if (unsupported_.shouldReport(static_cast<uint64_t>(format), kUnsupportedStorage)) {
            IPR_REPORT_ERROR("WebGPU", "the device cannot write texture format ", static_cast<int>(format), " from shaders");
        }
        return nullptr;
    }
    if (width > capabilities_.maxTextureDimension2D || height > capabilities_.maxTextureDimension2D) {
        IPR_REPORT_ERROR("WebGPU", "a ", width, " x ", height, " texture exceeds the device's limit of ", capabilities_.maxTextureDimension2D);
        return nullptr;
    }
    return textures_.acquire(
        {width, height, static_cast<uint64_t>(format), static_cast<uint64_t>(native), flags.mipmapped, false},
        [this, flags](const TexturePoolKey &key) {
            Texture::Descriptor descriptor;
            descriptor.width = static_cast<uint32_t>(key.width);
            descriptor.height = static_cast<uint32_t>(key.height);
            descriptor.format = static_cast<WGPUTextureFormat>(key.format);
            descriptor.usage = static_cast<WGPUTextureUsage>(key.usage);
            descriptor.mipLevelCount = flags.mipmapped ? mipLevelCount(descriptor.width, descriptor.height) : 1;
            descriptor.label = "IPR pooled texture";
            return Texture::create(device_, descriptor);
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
    return {statistics.evictedTextures, statistics.evictedBytes, statistics.idleBytes, std::move(statistics.evicted)};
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

uint64_t TexturePool::residentBytes() const {
    return textures_.residentBytes();
}

uint64_t TexturePool::inUseBytes() const {
    return textures_.inUseBytes();
}

size_t TexturePool::totalCachedTextures() const {
    return textures_.count();
}

} // namespace ipr::webgpu
