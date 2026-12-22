//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/PixelFormat.h"
#include <algorithm>
#include <bit>

namespace ipr::vulkan {

VkFormat imageFormat(PixelFormat format, const DeviceCapabilities &capabilities) {
    const VkImageUsageFlags baseUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    VkFormat candidate = VK_FORMAT_UNDEFINED;
    switch (format) {
        case PixelFormat::Invalid:
            return VK_FORMAT_UNDEFINED;
        case PixelFormat::BGRA8Unorm:
            if (capabilities.supportsFormat(VK_FORMAT_R8G8B8A8_UNORM, baseUsage, true)) {
                return VK_FORMAT_R8G8B8A8_UNORM;
            }
            candidate = VK_FORMAT_B8G8R8A8_UNORM;
            break;
        case PixelFormat::R16Unorm:
            candidate = VK_FORMAT_R16_UNORM;
            break;
        case PixelFormat::R32Float:
            candidate = VK_FORMAT_R32_SFLOAT;
            break;
        case PixelFormat::RGBA16Unorm:
            candidate = VK_FORMAT_R16G16B16A16_UNORM;
            break;
        case PixelFormat::RGBA16Float:
            candidate = VK_FORMAT_R16G16B16A16_SFLOAT;
            break;
        case PixelFormat::RGBA32Float:
            candidate = VK_FORMAT_R32G32B32A32_SFLOAT;
            break;
        case PixelFormat::RGB10A2Unorm:
            candidate = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
            break;
        case PixelFormat::RG16Float:
            candidate = VK_FORMAT_R16G16_SFLOAT;
            break;
    }
    if (!capabilities.supportsFormat(candidate, baseUsage)) {
        return VK_FORMAT_UNDEFINED;
    }
    return candidate;
}

VkFormat cpuBGRAImageFormat(const DeviceCapabilities &capabilities) {
    const VkImageUsageFlags usage =
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (capabilities.supportsFormat(VK_FORMAT_B8G8R8A8_UNORM, usage)) {
        return VK_FORMAT_B8G8R8A8_UNORM;
    }
    if (capabilities.supportsFormat(VK_FORMAT_R8G8B8A8_UNORM, usage)) {
        return VK_FORMAT_R8G8B8A8_UNORM;
    }
    return VK_FORMAT_UNDEFINED;
}

std::optional<PixelFormat> pixelFormat(VkFormat format) {
    switch (format) {
        case VK_FORMAT_B8G8R8A8_UNORM:
        case VK_FORMAT_R8G8B8A8_UNORM:
            return PixelFormat::BGRA8Unorm;
        case VK_FORMAT_R16_UNORM:
            return PixelFormat::R16Unorm;
        case VK_FORMAT_R32_SFLOAT:
            return PixelFormat::R32Float;
        case VK_FORMAT_R16G16B16A16_UNORM:
            return PixelFormat::RGBA16Unorm;
        case VK_FORMAT_R16G16B16A16_SFLOAT:
            return PixelFormat::RGBA16Float;
        case VK_FORMAT_R32G32B32A32_SFLOAT:
            return PixelFormat::RGBA32Float;
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
            return PixelFormat::RGB10A2Unorm;
        case VK_FORMAT_R16G16_SFLOAT:
            return PixelFormat::RG16Float;
        default:
            return std::nullopt;
    }
}

PixelFormat corePixelFormat(VkFormat format) {
    return pixelFormat(format).value_or(PixelFormat::Invalid);
}

TextureUsage coreUsage(VkImageUsageFlags usage) {
    TextureUsage result = TextureUsage::Unknown;
    if ((usage & VK_IMAGE_USAGE_SAMPLED_BIT) != 0) {
        result = result | TextureUsage::ShaderRead;
    }
    if ((usage & VK_IMAGE_USAGE_STORAGE_BIT) != 0) {
        result = result | TextureUsage::ShaderWrite;
    }
    if ((usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0) {
        result = result | TextureUsage::RenderTarget;
    }
    return result;
}

DestinationPrecision destinationPrecision(VkFormat format) {
    switch (format) {
        case VK_FORMAT_B8G8R8A8_UNORM:
        case VK_FORMAT_B8G8R8A8_SRGB:
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_R8G8B8A8_SRGB:
            return DestinationPrecision::Unorm8;
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
            return DestinationPrecision::Unorm10;
        case VK_FORMAT_R16G16B16A16_UNORM:
            return DestinationPrecision::Unorm16;
        case VK_FORMAT_R16G16B16A16_SFLOAT:
            return DestinationPrecision::Float16;
        case VK_FORMAT_R32G32B32A32_SFLOAT:
            return DestinationPrecision::Float32;
        default:
            return DestinationPrecision::Unknown;
    }
}

uint32_t bytesPerPixel(VkFormat format) {
    switch (format) {
        case VK_FORMAT_R8_UNORM:
            return 1;
        case VK_FORMAT_R16_UNORM:
            return 2;
        case VK_FORMAT_B8G8R8A8_UNORM:
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        case VK_FORMAT_R16G16_SFLOAT:
        case VK_FORMAT_R32_SFLOAT:
            return 4;
        case VK_FORMAT_R16G16B16A16_UNORM:
        case VK_FORMAT_R16G16B16A16_SFLOAT:
            return 8;
        case VK_FORMAT_R32G32B32A32_SFLOAT:
            return 16;
        default:
            return 0;
    }
}

VkImageUsageFlags imageUsageFlags(
    TextureUsage usage,
    VkFormat format,
    const DeviceCapabilities &capabilities
) {
    if (format == VK_FORMAT_UNDEFINED) {
        return 0;
    }
    VkImageUsageFlags flags = 0;
    if ((static_cast<uint8_t>(usage) & static_cast<uint8_t>(TextureUsage::ShaderRead)) != 0) {
        flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
    }
    if ((static_cast<uint8_t>(usage) & static_cast<uint8_t>(TextureUsage::ShaderWrite)) != 0) {
        flags |= VK_IMAGE_USAGE_STORAGE_BIT;
    }
    if ((static_cast<uint8_t>(usage) & static_cast<uint8_t>(TextureUsage::RenderTarget)) != 0) {
        flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (capabilities.supportsRasterizationOrderColorAttachmentAccess) {
            flags |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
        }
    }
    if (flags == 0) {
        return 0;
    }
    if (!capabilities.supportsFormat(format, flags)) {
        return 0;
    }
    // Include transfer source and destination usages when supported so copies, mip blits and
    // readbacks never need an intermediate conversion.
    if (capabilities.supportsFormat(format, flags | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
        flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    if (capabilities.supportsFormat(format, flags | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        flags |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }
    return flags;
}

uint32_t mipLevelCountForSize(uint32_t width, uint32_t height) {
    const uint32_t largest = std::max(width, height);
    return largest > 0 ? static_cast<uint32_t>(std::bit_width(largest)) : 1u;
}

} // namespace ipr::vulkan
