//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/TextureDescriptor.h"
#include "Vulkan/Device.h"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <optional>

namespace ipr::vulkan {

/// Maps `ipr::PixelFormat` to `VkFormat`, returning `VK_FORMAT_UNDEFINED` when `capabilities` does
/// not support sampling and rendering on that format.
VkFormat imageFormat(PixelFormat format, const DeviceCapabilities &capabilities);

/// Preferred 8-bit format for CPU-uploaded BGRA8 textures (atlases, standalone images, LUTs),
/// avoiding CPU channel swapping when `VK_FORMAT_B8G8R8A8_UNORM` is supported.
VkFormat cpuBGRAImageFormat(const DeviceCapabilities &capabilities);

/// Maps a `VkFormat` back to `ipr::PixelFormat` when one corresponds to it.
std::optional<PixelFormat> pixelFormat(VkFormat format);

/// Maps a `VkFormat` back to `ipr::PixelFormat`, or `PixelFormat::Invalid` when none corresponds.
PixelFormat corePixelFormat(VkFormat format);

/// Translates `VkImageUsageFlags` back to Core's `TextureUsage`.
TextureUsage coreUsage(VkImageUsageFlags usage);

/// Core's destination precision class for `format`.
DestinationPrecision destinationPrecision(VkFormat format);

/// Bytes per texel of `format`, or 0 for unsupported formats.
uint32_t bytesPerPixel(VkFormat format);

/// Translates `ipr::TextureUsage` to `VkImageUsageFlags`, verifying format support in `capabilities`.
VkImageUsageFlags imageUsageFlags(
    TextureUsage usage,
    VkFormat format,
    const DeviceCapabilities &capabilities
);

/// Maximum mipmap chain length for `width` x `height`.
uint32_t mipLevelCountForSize(uint32_t width, uint32_t height);

} // namespace ipr::vulkan
