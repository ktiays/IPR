//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/TexturePool.h"
#include "Vulkan/PixelFormat.h"

namespace ipr::vulkan {

using rendering::TexturePoolKey;

namespace {

constexpr unsigned kUnsupportedFormat = 1;
constexpr unsigned kUnsupportedStorage = 2;

TexturePoolKey imageKey(const Image &image) {
    return {
        image.width(),
        image.height(),
        static_cast<uint64_t>(image.format()),
        static_cast<uint64_t>(image.usage()),
        image.mipLevelCount() > 1,
        false,
    };
}

} // namespace

VkImageUsageFlags creationUsage(VkFormat format, TextureUsage usage, const DeviceCapabilities &capabilities) {
    VkImageUsageFlags result = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (capabilities.supportsRasterizationOrderColorAttachmentAccess) {
        result |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    }
    if ((static_cast<uint8_t>(usage) & static_cast<uint8_t>(TextureUsage::ShaderWrite)) != 0) {
        result |= VK_IMAGE_USAGE_STORAGE_BIT;
    }
    if (!capabilities.supportsFormat(format, result)) {
        return 0;
    }
    if (capabilities.supportsFormat(format, result | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
        result |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    if (capabilities.supportsFormat(format, result | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        result |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }
    return result;
}

TexturePool::TexturePool(Device &device, uint64_t byteBudget)
    : device_(device) {
    if (byteBudget > 0) {
        textures_.setByteBudget(byteBudget);
    }
}

std::shared_ptr<Image> TexturePool::acquireTexture(
    size_t width,
    size_t height,
    TextureDescriptor descriptor,
    TexturePoolFlags flags
) {
    const VkFormat format = imageFormat(descriptor.pixelFormat, device_.capabilities());
    if (format == VK_FORMAT_UNDEFINED) {
        if (unsupported_.shouldReport(static_cast<uint64_t>(descriptor.pixelFormat), kUnsupportedFormat)) {
            IPR_REPORT_ERROR("Vulkan", "the device has no image format for Core format ", static_cast<int>(descriptor.pixelFormat));
        }
        return nullptr;
    }
    return acquireTexture(width, height, format, descriptor.usage, flags);
}

std::shared_ptr<Image> TexturePool::acquireTexture(
    size_t width,
    size_t height,
    VkFormat format,
    TextureUsage usage,
    TexturePoolFlags flags
) {
    const VkImageUsageFlags native = creationUsage(format, usage, device_.capabilities());
    if (native == 0) {
        if (unsupported_.shouldReport(static_cast<uint64_t>(format), kUnsupportedStorage)) {
            IPR_REPORT_ERROR("Vulkan", "the device does not support requested usage on VkFormat ", static_cast<int>(format));
        }
        return nullptr;
    }
    const uint32_t maxDimension = device_.capabilities().maxTextureDimension2D;
    if (width > maxDimension || height > maxDimension) {
        IPR_REPORT_ERROR("Vulkan", "a ", width, " x ", height, " image exceeds the device's limit of ", maxDimension);
        return nullptr;
    }
    return textures_.acquire(
        {width, height, static_cast<uint64_t>(format), static_cast<uint64_t>(native), flags.mipmapped, false},
        [this, flags, maxDimension](const TexturePoolKey &key) -> std::shared_ptr<Image> {
            if (key.width > maxDimension || key.height > maxDimension) {
                return nullptr;
            }
            Image::Descriptor descriptor;
            descriptor.width = static_cast<uint32_t>(key.width);
            descriptor.height = static_cast<uint32_t>(key.height);
            descriptor.format = static_cast<VkFormat>(key.format);
            descriptor.usage = static_cast<VkImageUsageFlags>(key.usage);
            descriptor.mipLevelCount = flags.mipmapped ? mipLevelCountForSize(descriptor.width, descriptor.height) : 1u;
            return Image::create(device_, descriptor);
        },
        [](const std::shared_ptr<Image> &image) { return image->allocatedBytes(); },
        flags.exactSize,
        flags.exactDimensions
    );
}

bool TexturePool::releaseTexture(const std::shared_ptr<Image> &image) {
    return image && textures_.release(imageKey(*image), image);
}

bool TexturePool::removeTextureForPersistentUse(const std::shared_ptr<Image> &image) {
    return image && textures_.removeForPersistentUse(imageKey(*image), image);
}

bool TexturePool::returnTextureFromPersistentUse(const std::shared_ptr<Image> &image) {
    return image && textures_.returnFromPersistentUse(imageKey(*image), image, image->allocatedBytes());
}

TexturePool::EndFrameStatistics TexturePool::endFrame(uint64_t idleReserveBytes) {
    auto statistics = textures_.endFrame(idleReserveBytes);
    return {
        statistics.evictedTextures,
        statistics.evictedBytes,
        statistics.idleBytes,
        std::move(statistics.evicted),
    };
}

void TexturePool::purge() {
    textures_.purge();
    device_.imageMemory().trimEmptySlabs();
}

void TexturePool::setFrameMetrics(std::shared_ptr<FrameMetrics> metrics) {
    textures_.setFrameMetrics(std::move(metrics));
}

void TexturePool::setByteBudget(uint64_t bytes) {
    textures_.setByteBudget(bytes);
}

} // namespace ipr::vulkan
