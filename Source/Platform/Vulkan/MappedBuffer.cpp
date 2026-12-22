//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/MappedBuffer.h"
#include "Vulkan/DeviceMemory.h"

namespace ipr::vulkan {

MappedBuffer::~MappedBuffer() {
    if (contents_) {
        vkUnmapMemory(device_, memory_);
    }
    vkDestroyBuffer(device_, buffer_, nullptr);
    vkFreeMemory(device_, memory_, nullptr);
}

VkResult MappedBuffer::create(VkPhysicalDevice physicalDevice, VkDeviceSize size, VkBufferUsageFlags usage) {
    if (!size || !usage || buffer_) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer candidate = VK_NULL_HANDLE;
    auto result = vkCreateBuffer(device_, &info, nullptr, &candidate);
    if (result != VK_SUCCESS) {
        return result;
    }
    buffer_ = candidate;
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device_, buffer_, &requirements);
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &properties);
    result = allocateDeviceMemory(device_, properties, requirements,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, memory_);
    if (result != VK_SUCCESS) {
        return result;
    }
    result = vkBindBufferMemory(device_, buffer_, memory_, 0);
    if (result != VK_SUCCESS) {
        return result;
    }
    void *candidateContents = nullptr;
    result = vkMapMemory(device_, memory_, 0, size, 0, &candidateContents);
    if (result == VK_SUCCESS) {
        contents_ = candidateContents;
        size_ = size;
    }
    return result;
}

} // namespace ipr::vulkan
