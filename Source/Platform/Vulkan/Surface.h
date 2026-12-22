//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <vulkan/vulkan.h>
#include <optional>
#include <span>

namespace ipr::vulkan {

/// Android native-window dimensions are authoritative across resize. Convert them to the
/// presentation image's orientation, then clamp to the surface's advertised image limits.
std::optional<VkExtent2D> surfaceImageExtent(const VkSurfaceCapabilitiesKHR &capabilities, int32_t width, int32_t height);
VkExtent2D surfaceWindowExtent(VkExtent2D imageExtent, VkSurfaceTransformFlagBitsKHR transform);
std::optional<uint32_t> surfaceImageCount(const VkSurfaceCapabilitiesKHR &capabilities);
/// Selects an explicitly advertised normalized color format; never silently selects sRGB storage.
std::optional<VkSurfaceFormatKHR> surfaceColorFormat(std::span<const VkSurfaceFormatKHR> formats);

} // namespace ipr::vulkan
