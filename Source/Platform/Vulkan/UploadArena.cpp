//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/UploadArena.h"
#include "Diagnostics/Diagnostics.h"
#include "Vulkan/DeviceMemory.h"
#include <algorithm>
#include <cstring>

namespace ipr::vulkan {

namespace {

constexpr const char *kCategory = "VulkanUploadArena";

size_t alignUp(size_t value, size_t alignment) {
    if (alignment <= 1) {
        return value;
    }
    const size_t remainder = value % alignment;
    return remainder == 0 ? value : value + (alignment - remainder);
}

} // namespace

UploadArena::UploadArena(
    Device &device,
    VkBufferUsageFlags usage,
    size_t minimumChunkBytes,
    bool hostVisible
)
    : device_(device),
      usage_(usage),
      minimumChunkBytes_(std::max<size_t>(4096, minimumChunkBytes)),
      hostVisible_(hostVisible),
      poolState_(std::make_shared<PoolState>()) {}

UploadArena::~UploadArena() {
    poolState_->alive = false;
    purge();
}

bool UploadArena::allocateChunk(size_t minimumBytes, Chunk &outChunk) {
    size_t capacity = minimumChunkBytes_;
    while (capacity < minimumBytes) {
        capacity *= 2;
    }

    VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufferInfo.size = capacity;
    bufferInfo.usage = usage_;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkBuffer buffer = VK_NULL_HANDLE;
    if (vkCreateBuffer(device_.device(), &bufferInfo, nullptr, &buffer) != VK_SUCCESS) {
        IPR_REPORT_ERROR(kCategory, "vkCreateBuffer failed");
        return false;
    }

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device_.device(), buffer, &requirements);

    const VkMemoryPropertyFlags memoryFlags = hostVisible_
        ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
        : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (allocateDeviceMemory(
            device_.device(),
            device_.memoryProperties(),
            requirements,
            memoryFlags,
            memory
        ) != VK_SUCCESS) {
        vkDestroyBuffer(device_.device(), buffer, nullptr);
        IPR_REPORT_ERROR(kCategory, "allocateDeviceMemory failed for VkBuffer");
        return false;
    }

    if (vkBindBufferMemory(device_.device(), buffer, memory, 0) != VK_SUCCESS) {
        vkFreeMemory(device_.device(), memory, nullptr);
        vkDestroyBuffer(device_.device(), buffer, nullptr);
        IPR_REPORT_ERROR(kCategory, "vkBindBufferMemory failed");
        return false;
    }

    void *mapped = nullptr;
    if (hostVisible_) {
        if (vkMapMemory(device_.device(), memory, 0, capacity, 0, &mapped) != VK_SUCCESS || !mapped) {
            vkFreeMemory(device_.device(), memory, nullptr);
            vkDestroyBuffer(device_.device(), buffer, nullptr);
            IPR_REPORT_ERROR(kCategory, "vkMapMemory failed");
            return false;
        }
    }

    outChunk.buffer = buffer;
    outChunk.memory = memory;
    outChunk.capacity = capacity;
    outChunk.cursor = 0;
    outChunk.mapped = static_cast<uint8_t *>(mapped);
    ++allocationsSinceReset_;
    return true;
}

void UploadArena::destroyChunk(Chunk chunk) {
    VkDevice vkDevice = device_.device();
    const bool mapped = chunk.mapped != nullptr;
    device_.retire([vkDevice, buffer = chunk.buffer, memory = chunk.memory, mapped]() {
        if (mapped && memory != VK_NULL_HANDLE) {
            vkUnmapMemory(vkDevice, memory);
        }
        if (buffer != VK_NULL_HANDLE) {
            vkDestroyBuffer(vkDevice, buffer, nullptr);
        }
        if (memory != VK_NULL_HANDLE) {
            vkFreeMemory(vkDevice, memory, nullptr);
        }
    });
}

BufferAllocation UploadArena::allocate(const void *data, size_t size, size_t alignment) {
    if (size == 0) {
        size = 4;
    }
    const size_t effectiveAlignment = std::max<size_t>(4, alignment);

    if (!activeChunks_.empty()) {
        Chunk &current = activeChunks_.back();
        const size_t alignedOffset = alignUp(static_cast<size_t>(current.cursor), effectiveAlignment);
        if (alignedOffset + size <= current.capacity) {
            current.cursor = alignedOffset + size;
            uint8_t *destination = current.mapped ? (current.mapped + alignedOffset) : nullptr;
            if (data && destination) {
                std::memcpy(destination, data, size);
            }
            return {current.buffer, alignedOffset, size, destination};
        }
    }

    for (size_t index = 0; index < poolState_->freeChunks.size(); ++index) {
        if (poolState_->freeChunks[index].capacity >= size) {
            Chunk reused = poolState_->freeChunks[index];
            poolState_->freeChunks.erase(poolState_->freeChunks.begin() + static_cast<ptrdiff_t>(index));
            reused.cursor = size;
            if (data && reused.mapped) {
                std::memcpy(reused.mapped, data, size);
            }
            activeChunks_.push_back(reused);
            return {reused.buffer, 0, size, reused.mapped};
        }
    }

    Chunk created{};
    if (!allocateChunk(size, created)) {
        return {};
    }
    created.cursor = size;
    if (data && created.mapped) {
        std::memcpy(created.mapped, data, size);
    }
    activeChunks_.push_back(created);
    return {created.buffer, 0, size, created.mapped};
}

void UploadArena::endFrame() {
    if (activeChunks_.empty()) {
        return;
    }
    std::vector<Chunk> used = std::move(activeChunks_);
    activeChunks_.clear();
    VkDevice vkDevice = device_.device();
    std::shared_ptr<PoolState> state = poolState_;
    device_.retire([vkDevice, state, used = std::move(used)]() mutable {
        if (state->alive) {
            for (Chunk &chunk : used) {
                chunk.cursor = 0;
                state->freeChunks.push_back(chunk);
            }
            return;
        }
        for (Chunk &chunk : used) {
            if (chunk.mapped && chunk.memory != VK_NULL_HANDLE) {
                vkUnmapMemory(vkDevice, chunk.memory);
            }
            if (chunk.buffer != VK_NULL_HANDLE) {
                vkDestroyBuffer(vkDevice, chunk.buffer, nullptr);
            }
            if (chunk.memory != VK_NULL_HANDLE) {
                vkFreeMemory(vkDevice, chunk.memory, nullptr);
            }
        }
    });
}

void UploadArena::purge() {
    for (Chunk &chunk : activeChunks_) {
        destroyChunk(chunk);
    }
    activeChunks_.clear();
    for (Chunk &chunk : poolState_->freeChunks) {
        destroyChunk(chunk);
    }
    poolState_->freeChunks.clear();
}

} // namespace ipr::vulkan
