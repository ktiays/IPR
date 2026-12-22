//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Surface.h"
#include <algorithm>
#include <limits>

namespace ipr::vulkan {
namespace {

bool swapsAxes(VkSurfaceTransformFlagBitsKHR transform) {
    return (transform & (VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR |
        VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR)) != 0;
}

} // namespace

std::optional<VkExtent2D> surfaceImageExtent(const VkSurfaceCapabilitiesKHR &capabilities, int32_t width, int32_t height) {
    const auto transform = uint32_t(capabilities.currentTransform);
    if (width <= 0 || height <= 0 || transform == 0 ||
        transform > VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR || (transform & (transform - 1)) != 0 ||
        !(capabilities.supportedTransforms & transform) ||
        capabilities.minImageExtent.width > capabilities.maxImageExtent.width ||
        capabilities.minImageExtent.height > capabilities.maxImageExtent.height) {
        return std::nullopt;
    }
    const bool rotated = swapsAxes(capabilities.currentTransform);
    VkExtent2D extent{
        std::clamp(uint32_t(rotated ? height : width), capabilities.minImageExtent.width, capabilities.maxImageExtent.width),
        std::clamp(uint32_t(rotated ? width : height), capabilities.minImageExtent.height, capabilities.maxImageExtent.height)
    };
    if (!extent.width || !extent.height) {
        return std::nullopt;
    }
    return extent;
}

VkExtent2D surfaceWindowExtent(VkExtent2D imageExtent, VkSurfaceTransformFlagBitsKHR transform) {
    return swapsAxes(transform) ? VkExtent2D{imageExtent.height, imageExtent.width} : imageExtent;
}

std::optional<uint32_t> surfaceImageCount(const VkSurfaceCapabilitiesKHR &capabilities) {
    if (!capabilities.minImageCount || (capabilities.maxImageCount && capabilities.maxImageCount < capabilities.minImageCount)) {
        return std::nullopt;
    }
    auto count = capabilities.minImageCount;
    if (count != std::numeric_limits<uint32_t>::max()) {
        ++count;
    }
    return capabilities.maxImageCount ? std::min(count, capabilities.maxImageCount) : count;
}

std::optional<VkSurfaceFormatKHR> surfaceColorFormat(std::span<const VkSurfaceFormatKHR> formats) {
    for (auto format : formats) {
        if ((format.format == VK_FORMAT_R8G8B8A8_UNORM || format.format == VK_FORMAT_B8G8R8A8_UNORM) &&
            format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return format;
        }
    }
    return std::nullopt;
}

} // namespace ipr::vulkan
