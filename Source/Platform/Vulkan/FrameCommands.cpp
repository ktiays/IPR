//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/FrameCommands.h"

namespace ipr::vulkan {

FrameCommands::~FrameCommands() {
    vkDestroyCommandPool(device_, pool_, nullptr);
    vkDestroyFence(device_, completionFence_, nullptr);
    vkDestroySemaphore(device_, imageAcquired_, nullptr);
}

VkResult FrameCommands::create(uint32_t queueFamily) {
    if (pool_) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.queueFamilyIndex = queueFamily;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VkCommandPool candidatePool = VK_NULL_HANDLE;
    auto result = vkCreateCommandPool(device_, &pool, nullptr, &candidatePool);
    if (result != VK_SUCCESS) {
        return result;
    }
    pool_ = candidatePool;
    VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocation.commandPool = pool_;
    allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocation.commandBufferCount = 1;
    VkCommandBuffer candidateBuffer = VK_NULL_HANDLE;
    result = vkAllocateCommandBuffers(device_, &allocation, &candidateBuffer);
    if (result != VK_SUCCESS) {
        return result;
    }
    buffer_ = candidateBuffer;
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence candidateFence = VK_NULL_HANDLE;
    result = vkCreateFence(device_, &fence, nullptr, &candidateFence);
    if (result != VK_SUCCESS) {
        return result;
    }
    completionFence_ = candidateFence;
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore candidateSemaphore = VK_NULL_HANDLE;
    result = vkCreateSemaphore(device_, &semaphore, nullptr, &candidateSemaphore);
    if (result == VK_SUCCESS) {
        imageAcquired_ = candidateSemaphore;
    }
    return result;
}

} // namespace ipr::vulkan
