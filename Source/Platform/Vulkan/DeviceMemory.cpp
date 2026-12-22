//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/DeviceMemory.h"

namespace ipr::vulkan {

VkResult allocateDeviceMemory(
    VkDevice device,
    const VkPhysicalDeviceMemoryProperties &properties,
    VkMemoryRequirements requirements,
    VkMemoryPropertyFlags flags,
    VkDeviceMemory &memory
) {
    memory = VK_NULL_HANDLE;
    if (requirements.size == 0) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkResult result = VK_ERROR_FEATURE_NOT_PRESENT;
    for (uint32_t index = 0; index < properties.memoryTypeCount; ++index) {
        const auto &type = properties.memoryTypes[index];
        // Device creation does not enable protected or AMD device-coherent memory.
        const VkMemoryPropertyFlags unsupported = VK_MEMORY_PROPERTY_PROTECTED_BIT |
            VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD;
        if (!(requirements.memoryTypeBits & (1u << index)) ||
            (type.propertyFlags & flags) != flags || (type.propertyFlags & unsupported)) {
            continue;
        }
        result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
        if (requirements.size > properties.memoryHeaps[type.heapIndex].size) {
            continue;
        }
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = index;
        VkDeviceMemory candidate = VK_NULL_HANDLE;
        result = vkAllocateMemory(device, &allocation, nullptr, &candidate);
        if (result == VK_SUCCESS) {
            memory = candidate;
            return result;
        }
        if (result != VK_ERROR_OUT_OF_DEVICE_MEMORY) {
            return result;
        }
    }
    return result;
}

} // namespace ipr::vulkan
