//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/DeviceMemory.h"
#include "Support/TestSupport.h"
#include <array>
#include <vector>

namespace {

VkDevice const kDevice = reinterpret_cast<VkDevice>(uintptr_t(0x100));
VkDeviceMemory const kMemory = reinterpret_cast<VkDeviceMemory>(uintptr_t(0x200));
VkPhysicalDeviceMemoryProperties properties;
std::array<VkResult, VK_MAX_MEMORY_TYPES> results;
std::vector<uint32_t> attempts;
VkMemoryRequirements requirements;

void reset() {
    properties = {};
    properties.memoryTypeCount = 3;
    properties.memoryHeapCount = 2;
    properties.memoryHeaps[0].size = 4096;
    properties.memoryHeaps[1].size = 8192;
    properties.memoryTypes[0] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0};
    properties.memoryTypes[1] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 1};
    properties.memoryTypes[2] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 1};
    results.fill(VK_SUCCESS);
    attempts.clear();
    requirements = {1024, 256, 7};
}

VkResult allocate(VkDeviceMemory &memory, VkMemoryPropertyFlags flags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) {
    return ipr::vulkan::allocateDeviceMemory(kDevice, properties, requirements, flags, memory);
}

void compatibleTypesOnly() {
    reset();
    requirements.memoryTypeBits = 6;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    CHECK_EQUAL(allocate(memory), VK_SUCCESS);
    CHECK_EQUAL(memory, kMemory);
    CHECK(attempts == std::vector<uint32_t>{1});
    attempts.clear();
    memory = VK_NULL_HANDLE;
    CHECK_EQUAL(allocate(memory, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT), VK_SUCCESS);
    CHECK(attempts == std::vector<uint32_t>{2});
}

void exhaustedTypeTriesNext() {
    reset();
    results[0] = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    CHECK_EQUAL(allocate(memory), VK_SUCCESS);
    CHECK_EQUAL(memory, kMemory);
    CHECK((attempts == std::vector<uint32_t>{0, 1}));
}

void undersizedHeapsAreSkipped() {
    reset();
    requirements.size = 6000;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    CHECK_EQUAL(allocate(memory), VK_SUCCESS);
    CHECK(attempts == std::vector<uint32_t>{1});
    attempts.clear();
    memory = VK_NULL_HANDLE;
    requirements.size = 16384;
    CHECK_EQUAL(allocate(memory), VK_ERROR_OUT_OF_DEVICE_MEMORY);
    CHECK_EQUAL(memory, VK_NULL_HANDLE);
    CHECK(attempts.empty());
}

void noCompatibleTypeDoesNotCallDriver() {
    reset();
    requirements.memoryTypeBits = 4;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    CHECK_EQUAL(allocate(memory), VK_ERROR_FEATURE_NOT_PRESENT);
    CHECK_EQUAL(memory, VK_NULL_HANDLE);
    CHECK(attempts.empty());
}

void failuresDoNotPublishHandles() {
    for (VkResult failure : {VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_DEVICE_LOST, VK_ERROR_UNKNOWN}) {
        reset();
        results[0] = failure;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        CHECK_EQUAL(allocate(memory), failure);
        CHECK_EQUAL(memory, VK_NULL_HANDLE);
        CHECK(attempts == std::vector<uint32_t>{0});
    }
    reset();
    results.fill(VK_ERROR_OUT_OF_DEVICE_MEMORY);
    VkDeviceMemory memory = VK_NULL_HANDLE;
    CHECK_EQUAL(allocate(memory), VK_ERROR_OUT_OF_DEVICE_MEMORY);
    CHECK_EQUAL(memory, VK_NULL_HANDLE);
    CHECK((attempts == std::vector<uint32_t>{0, 1}));
}

void disabledFeaturesAreExcluded() {
    reset();
    properties.memoryTypes[0].propertyFlags |= VK_MEMORY_PROPERTY_PROTECTED_BIT;
    properties.memoryTypes[1].propertyFlags |= VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    CHECK_EQUAL(allocate(memory), VK_ERROR_FEATURE_NOT_PRESENT);
    CHECK_EQUAL(memory, VK_NULL_HANDLE);
    CHECK(attempts.empty());
}

void emptyAllocationDoesNotCallDriver() {
    reset();
    requirements.size = 0;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    CHECK_EQUAL(allocate(memory), VK_ERROR_INITIALIZATION_FAILED);
    CHECK_EQUAL(memory, VK_NULL_HANDLE);
    CHECK(attempts.empty());
}

} // namespace

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(
    VkDevice device,
    const VkMemoryAllocateInfo *allocation,
    const VkAllocationCallbacks *callbacks,
    VkDeviceMemory *memory
) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(callbacks, nullptr);
    CHECK_EQUAL(allocation->sType, VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    CHECK_EQUAL(allocation->pNext, nullptr);
    CHECK_EQUAL(allocation->allocationSize, requirements.size);
    CHECK_LESS(allocation->memoryTypeIndex, properties.memoryTypeCount);
    attempts.push_back(allocation->memoryTypeIndex);
    // A failure must not expose even an unspecified driver output as owned memory.
    *memory = kMemory;
    return results[allocation->memoryTypeIndex];
}

int main() {
    return iprtest::runTests({
        {"Only compatible types are allocated", compatibleTypesOnly},
        {"Device exhaustion tries remaining types", exhaustedTypeTriesNext},
        {"Heap capacity is checked before allocation", undersizedHeapsAreSkipped},
        {"Unsupported requirements avoid driver calls", noCompatibleTypeDoesNotCallDriver},
        {"Driver failures preserve result and empty ownership", failuresDoNotPublishHandles},
        {"Disabled optional memory features are excluded", disabledFeaturesAreExcluded},
        {"Empty allocations avoid driver calls", emptyAllocationDoesNotCallDriver},
    });
}
