//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/FrameCommands.h"
#include "Support/TestSupport.h"
#include <array>
#include <memory>

namespace {
VkDevice const kDevice = reinterpret_cast<VkDevice>(uintptr_t(0x100));
std::array<bool, 4> live;
unsigned creates;
unsigned failureIndex;
bool invalidRelease;

template <typename T> T handle(unsigned index) {
    return reinterpret_cast<T>(uintptr_t(index + 1));
}
VkResult create(unsigned index) {
    CHECK_EQUAL(creates++, index);
    live[index] = index != failureIndex;
    return live[index] ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;
}
void release(VkDevice device, uintptr_t value) {
    if (!value) {
        return;
    }
    if (device != kDevice || value > live.size() || !live[value - 1]) {
        invalidRelease = true;
        return;
    }
    live[value - 1] = false;
}
} // namespace

extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice device, const VkCommandPoolCreateInfo *info, const VkAllocationCallbacks *, VkCommandPool *pool) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(info->queueFamilyIndex, 3u);
    CHECK_EQUAL(info->flags, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT);
    *pool = handle<VkCommandPool>(0);
    return create(0);
}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo *info, VkCommandBuffer *buffer) {
    CHECK_EQUAL(device, kDevice);
    CHECK(live[0]);
    CHECK_EQUAL(info->commandPool, handle<VkCommandPool>(0));
    CHECK_EQUAL(info->commandBufferCount, 1u);
    CHECK_EQUAL(info->level, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    *buffer = handle<VkCommandBuffer>(1);
    return create(1);
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice device, const VkFenceCreateInfo *info, const VkAllocationCallbacks *, VkFence *fence) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(info->flags, 0u);
    *fence = handle<VkFence>(2);
    return create(2);
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice device, const VkSemaphoreCreateInfo *info, const VkAllocationCallbacks *, VkSemaphore *semaphore) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(info->flags, 0u);
    CHECK_EQUAL(info->pNext, nullptr);
    *semaphore = handle<VkSemaphore>(3);
    return create(3);
}
VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice device, VkCommandPool pool, const VkAllocationCallbacks *) {
    release(device, reinterpret_cast<uintptr_t>(pool));
    if (pool) {
        live[1] = false;
    }
}
VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice device, VkFence fence, const VkAllocationCallbacks *) {
    release(device, reinterpret_cast<uintptr_t>(fence));
}
VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice device, VkSemaphore semaphore, const VkAllocationCallbacks *) {
    release(device, reinterpret_cast<uintptr_t>(semaphore));
}
}

namespace {
void partialCreationNeverPublishesFailedHandles() {
    for (unsigned failure = 0; failure <= 4; ++failure) {
        live.fill(false);
        creates = 0;
        failureIndex = failure;
        invalidRelease = false;
        auto commands = std::make_unique<ipr::vulkan::FrameCommands>(kDevice);
        CHECK_EQUAL(commands->create(3), failure < 4 ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS);
        CHECK_EQUAL(creates, failure < 4 ? failure + 1 : 4);
        CHECK_EQUAL(commands->buffer(), failure > 1 ? handle<VkCommandBuffer>(1) : VK_NULL_HANDLE);
        CHECK_EQUAL(commands->completionFence(), failure > 2 ? handle<VkFence>(2) : VK_NULL_HANDLE);
        CHECK_EQUAL(commands->imageAcquired(), failure > 3 ? handle<VkSemaphore>(3) : VK_NULL_HANDLE);
        if (failure > 0) {
            CHECK_EQUAL(commands->create(3), VK_ERROR_INITIALIZATION_FAILED);
            CHECK_EQUAL(creates, failure < 4 ? failure + 1 : 4);
        }
        commands.reset();
        CHECK_FALSE(invalidRelease);
        for (bool owned : live) {
            CHECK_FALSE(owned);
        }
    }
}
} // namespace

int main() {
    return iprtest::runTests({
        {"Partial command creation releases only owned native resources", partialCreationNeverPublishesFailedHandles},
    });
}
