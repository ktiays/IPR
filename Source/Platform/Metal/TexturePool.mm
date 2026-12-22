//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/TexturePool.h"
#include "Metal/PixelFormat.h"
#include <algorithm>
#include <vector>

namespace ipr::metal {

using rendering::TexturePoolClass;
using rendering::TexturePoolKey;

namespace {
/// GPU-only textures share entries across read-only and render-target requests. Shader-write
/// textures (compute outputs) keep their own class so render targets keep lossless compression.
MTLTextureUsage foldedUsage(MTLTextureUsage usage, TexturePoolFlags flags) {
    if (flags.cpuWritable || flags.mipmapped) {
        return usage;
    }
    return usage | MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
}

TexturePoolKey textureKey(id<MTLTexture> texture) {
    return {texture.width, texture.height, texture.pixelFormat, texture.usage, texture.mipmapLevelCount > 1,
        texture.storageMode != MTLStorageModePrivate};
}
} // namespace

struct TexturePool::Storage {
    bool poisonsReleased = false;
    id<MTLDevice> device;
    rendering::TexturePoolStorage<id<MTLTexture>> textures;
};

TexturePool::TexturePool(id<MTLDevice> device) : storage_(std::make_unique<Storage>()) {
    storage_->device = device;
}

TexturePool::~TexturePool() = default;

id<MTLTexture> TexturePool::acquireTexture(size_t width, size_t height, ipr::TextureDescriptor descriptor) {
    const auto format = pixelFormat(descriptor.pixelFormat);
    if (format == MTLPixelFormatInvalid) {
        return nil;
    }
    return acquireTexture(width, height, format, textureUsage(descriptor.usage));
}

void TexturePool::setFrameMetrics(std::shared_ptr<FrameMetrics> metrics) {
    storage_->textures.setFrameMetrics(std::move(metrics));
}

void TexturePool::setByteBudget(uint64_t bytes) {
    storage_->textures.setByteBudget(bytes);
}

uint64_t TexturePool::byteBudget() const {
    return storage_->textures.byteBudget();
}

uint64_t TexturePool::residentBytes() const {
    return storage_->textures.residentBytes();
}

uint64_t TexturePool::inUseBytes() const {
    return storage_->textures.inUseBytes();
}

uint64_t TexturePool::peakInUseBytes() const {
    return storage_->textures.peakInUseBytes();
}

uint64_t TexturePool::peakResidentBytes() const {
    return storage_->textures.peakResidentBytes();
}

uint64_t TexturePool::budgetOverrunBytes() const {
    return storage_->textures.budgetOverrunBytes();
}

uint64_t TexturePool::workingSetBytes() const {
    return storage_->textures.workingSetBytes();
}

std::string TexturePool::describeResident() const {
    struct Line { uint64_t bytes; std::string text; };
    std::vector<Line> lines;
    storage_->textures.visitClasses([&](const TexturePoolClass &key, size_t count, size_t inUse, uint64_t bytes) {
        std::string flags;
        if (key.mipmapped) { flags += " mipmapped"; }
        if (key.cpuWritable) { flags += " cpuWritable"; }
        lines.push_back({bytes, "format " + std::to_string(key.format) + " usage " + std::to_string(key.usage) + flags +
            ": " + std::to_string(count) + " (" + std::to_string(inUse) + " in use) " + std::to_string(bytes) + " bytes"});
    });
    std::sort(lines.begin(), lines.end(), [](const Line &a, const Line &b) { return a.bytes > b.bytes; });
    std::string result;
    for (const auto &line : lines) {
        result += line.text;
        result.push_back('\n');
    }
    return result;
}

id<MTLTexture> TexturePool::acquireTexture(
    size_t width,
    size_t height,
    MTLPixelFormat pixelFormat,
    MTLTextureUsage usage,
    TexturePoolFlags flags
) {
    const MTLTextureUsage folded = foldedUsage(usage, flags);
    return storage_->textures.acquire(
        {width, height, pixelFormat, folded, flags.mipmapped, flags.cpuWritable},
        [this, flags](TexturePoolKey key) {
            MTLTextureDescriptor *descriptor = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:(MTLPixelFormat)key.format
                                             width:key.width
                                            height:key.height
                                         mipmapped:flags.mipmapped ? YES : NO];
            descriptor.usage = (MTLTextureUsage)key.usage;
            if (flags.cpuWritable) {
                #if TARGET_OS_IPHONE
                descriptor.storageMode = MTLStorageModeShared;
                #elif TARGET_OS_OSX
                descriptor.storageMode = MTLStorageModeManaged;
                #endif
            } else {
                // GPU-only intermediates: no host shadow copy, and render targets keep the
                // device's lossless compression.
                descriptor.storageMode = MTLStorageModePrivate;
            }
            return [storage_->device newTextureWithDescriptor:descriptor];
        },
        [](id<MTLTexture> texture) { return texture.allocatedSize; },
        flags.exactSize,
        flags.exactDimensions
    );
}

void TexturePool::setPoisonsReleasedTextures(bool poisons) {
    storage_->poisonsReleased = poisons;
}

bool TexturePool::poisonsReleasedTextures() const {
    return storage_->poisonsReleased;
}

bool TexturePool::releaseTexture(id<MTLTexture> texture) {
    return texture && storage_->textures.release(textureKey(texture), texture);
}

bool TexturePool::removeTextureForPersistentUse(id<MTLTexture> texture) {
    return storage_->textures.removeForPersistentUse(textureKey(texture), texture);
}

bool TexturePool::returnTextureFromPersistentUse(id<MTLTexture> texture) {
    return texture &&
           storage_->textures.returnFromPersistentUse(textureKey(texture), texture, texture.allocatedSize);
}

TexturePool::EndFrameStatistics TexturePool::endFrame() {
    auto statistics = storage_->textures.endFrame();
    return {statistics.evictedTextures, statistics.evictedBytes, statistics.idleBytes, std::move(statistics.evicted),
        std::move(statistics.evictedResourceBytes)};
}

void TexturePool::purge() {
    storage_->textures.purge();
}

size_t TexturePool::totalCachedTextures() const {
    return storage_->textures.count();
}

size_t TexturePool::totalMemoryUsage() const {
    return storage_->textures.totalBytes([](id<MTLTexture> texture) {
        size_t bytesPerPixel = 4;
        MTLPixelFormat format = texture.pixelFormat;
        if (format == MTLPixelFormatRGBA16Unorm || format == MTLPixelFormatRGBA16Float) {
            bytesPerPixel = 8;
        } else if (format == MTLPixelFormatR32Float) {
            bytesPerPixel = 4;
        } else if (format == MTLPixelFormatRGBA32Float) {
            bytesPerPixel = 16;
        }
        return texture.width * texture.height * bytesPerPixel;
    });
}

} // namespace ipr::metal
