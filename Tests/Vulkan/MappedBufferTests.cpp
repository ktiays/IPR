//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/MappedBuffer.h"
#include "Support/TestSupport.h"
#include <array>
#include <memory>

namespace {
VkDevice const kDevice = reinterpret_cast<VkDevice>(uintptr_t(0x100));
VkPhysicalDevice const kPhysical = reinterpret_cast<VkPhysicalDevice>(uintptr_t(0x200));
VkBuffer const kBuffer = reinterpret_cast<VkBuffer>(uintptr_t(0x300));
VkDeviceMemory const kMemory = reinterpret_cast<VkDeviceMemory>(uintptr_t(0x400));
std::array<uint8_t, 64> bytes;
unsigned calls;
unsigned failure;
bool bufferLive;
bool memoryLive;
bool mapped;
bool invalidRelease;
VkResult result(unsigned step) {
    CHECK_EQUAL(calls++, step);
    return failure == step ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
}
void reset(unsigned step) {
    calls = 0;
    failure = step;
    bufferLive = false;
    memoryLive = false;
    mapped = false;
    invalidRelease = false;
    bytes.fill(0);
}
} // namespace

extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice device, const VkBufferCreateInfo *info, const VkAllocationCallbacks *, VkBuffer *output) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(info->size, 64u);
    CHECK_EQUAL(info->usage, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    CHECK_EQUAL(info->sharingMode, VK_SHARING_MODE_EXCLUSIVE);
    *output = kBuffer;
    const auto status = result(0);
    bufferLive = status == VK_SUCCESS;
    return status;
}
VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements(VkDevice device, VkBuffer buffer, VkMemoryRequirements *requirements) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(buffer, kBuffer);
    CHECK(bufferLive);
    *requirements = {256, 64, 1};
}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice physical, VkPhysicalDeviceMemoryProperties *properties) {
    CHECK_EQUAL(physical, kPhysical);
    *properties = {};
    properties->memoryTypeCount = 1;
    properties->memoryTypes[0] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0};
    properties->memoryHeapCount = 1;
    properties->memoryHeaps[0].size = 1024;
}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo *info, const VkAllocationCallbacks *, VkDeviceMemory *output) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(info->allocationSize, 256u);
    CHECK_EQUAL(info->memoryTypeIndex, 0u);
    *output = kMemory;
    const auto status = result(1);
    memoryLive = status == VK_SUCCESS;
    return status;
}
VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory(VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize offset) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(buffer, kBuffer);
    CHECK_EQUAL(memory, kMemory);
    CHECK_EQUAL(offset, 0u);
    CHECK(bufferLive && memoryLive);
    return result(2);
}
VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size, VkMemoryMapFlags flags, void **output) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(memory, kMemory);
    CHECK_EQUAL(offset, 0u);
    CHECK_EQUAL(size, 64u);
    CHECK_EQUAL(flags, 0u);
    CHECK(memoryLive && !mapped);
    *output = bytes.data();
    const auto status = result(3);
    mapped = status == VK_SUCCESS;
    return status;
}
VKAPI_ATTR void VKAPI_CALL vkUnmapMemory(VkDevice device, VkDeviceMemory memory) {
    if (device != kDevice || memory != kMemory || !mapped || !memoryLive) {
        invalidRelease = true;
    }
    mapped = false;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice device, VkBuffer buffer, const VkAllocationCallbacks *) {
    if (!buffer) {
        return;
    }
    if (device != kDevice || buffer != kBuffer || !bufferLive || mapped) {
        invalidRelease = true;
    }
    bufferLive = false;
}
VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks *) {
    if (!memory) {
        return;
    }
    if (device != kDevice || memory != kMemory || !memoryLive || bufferLive || mapped) {
        invalidRelease = true;
    }
    memoryLive = false;
}
}

namespace {
void failuresNeverPublishAnInvalidMapping() {
    for (unsigned step = 0; step <= 4; ++step) {
        reset(step);
        auto buffer = std::make_unique<ipr::vulkan::MappedBuffer>(kDevice);
        CHECK_EQUAL(buffer->create(kPhysical, 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT),
            step == 4 ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY);
        CHECK_EQUAL(buffer->handle(), step > 0 ? kBuffer : VK_NULL_HANDLE);
        CHECK_EQUAL(buffer->contents(), step == 4 ? bytes.data() : nullptr);
        CHECK_EQUAL(buffer->size(), step == 4 ? 64u : 0u);
        if (step > 0) {
            CHECK_EQUAL(buffer->create(kPhysical, 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), VK_ERROR_INITIALIZATION_FAILED);
        }
        if (step == 4) {
            static_cast<uint8_t *>(buffer->contents())[63] = 42;
            CHECK_EQUAL(bytes[63], 42u);
        }
        buffer.reset();
        CHECK_FALSE(bufferLive || memoryLive || mapped || invalidRelease);
    }
}
void emptyBufferRequestsCannotReachDriver() {
    reset(4);
    ipr::vulkan::MappedBuffer buffer(kDevice);
    CHECK_EQUAL(buffer.create(kPhysical, 0, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), VK_ERROR_INITIALIZATION_FAILED);
    CHECK_EQUAL(buffer.create(kPhysical, 64, 0), VK_ERROR_INITIALIZATION_FAILED);
    CHECK_EQUAL(calls, 0u);
}
} // namespace

int main() {
    return iprtest::runTests({
        {"Mapping failures never publish or release invalid storage", failuresNeverPublishAnInvalidMapping},
        {"Empty mapped-buffer requests are rejected before allocation", emptyBufferRequestsCannotReachDriver},
    });
}
