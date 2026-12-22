//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <vulkan/vulkan.h>

namespace ipr::vulkan {

/// Allocates ordinary, unprotected storage without optional memory features. The caller must
/// provide an empty output handle and release successful allocations after native users finish.
/// Device-memory exhaustion tries other compatible types; other driver failures return unchanged.
VkResult allocateDeviceMemory(
    VkDevice device,
    const VkPhysicalDeviceMemoryProperties &properties,
    VkMemoryRequirements requirements,
    VkMemoryPropertyFlags flags,
    VkDeviceMemory &memory
);

} // namespace ipr::vulkan
