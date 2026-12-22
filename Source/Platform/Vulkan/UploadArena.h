//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Vulkan/Device.h"
#include <vulkan/vulkan.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace ipr::vulkan {

struct BufferAllocation {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    VkDeviceSize size = 0;
    uint8_t *mapped = nullptr;

    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};

/// Bump-allocates transient GPU buffer slices across growable chunks, retiring used chunks through
/// `Device::retire` at `endFrame()` so in-flight GPU reads or writes are never overwritten.
class UploadArena {
public:
    UploadArena(
        Device &device,
        VkBufferUsageFlags usage,
        size_t minimumChunkBytes = 256 * 1024,
        bool hostVisible = true
    );
    ~UploadArena();

    UploadArena(const UploadArena &) = delete;
    UploadArena &operator=(const UploadArena &) = delete;

    /// Allocates `size` bytes aligned to `alignment` (and copies `data` if non-null and host-visible).
    BufferAllocation allocate(const void *data, size_t size, size_t alignment);
    BufferAllocation allocate(size_t size, size_t alignment) {
        return allocate(nullptr, size, alignment);
    }

    /// Retires chunks touched since the previous `endFrame()` behind the latest submission fence.
    void endFrame();

    /// Releases all idle and active chunks (safe to call at any time; retired through `Device`).
    void purge();

    uint64_t bufferAllocationsAndReset() {
        const uint64_t count = allocationsSinceReset_;
        allocationsSinceReset_ = 0;
        return count;
    }

private:
    struct Chunk {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize capacity = 0;
        VkDeviceSize cursor = 0;
        uint8_t *mapped = nullptr;
    };

    bool allocateChunk(size_t minimumBytes, Chunk &outChunk);
    void destroyChunk(Chunk chunk);

    Device &device_;
    VkBufferUsageFlags usage_ = 0;
    size_t minimumChunkBytes_ = 0;
    bool hostVisible_ = true;
    uint64_t allocationsSinceReset_ = 0;

    std::vector<Chunk> activeChunks_;
    struct PoolState {
        bool alive = true;
        std::vector<Chunk> freeChunks;
    };
    std::shared_ptr<PoolState> poolState_;
};

} // namespace ipr::vulkan
