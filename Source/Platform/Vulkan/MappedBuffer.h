//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <vulkan/vulkan.h>

namespace ipr::vulkan {

/// Dedicated host-visible, coherent storage. CPU access and destruction require the owner
/// to finish conflicting GPU work first. No submission or waiting occurs here.
class MappedBuffer {
public:
    explicit MappedBuffer(VkDevice device) : device_(device) {}
    ~MappedBuffer();
    MappedBuffer(const MappedBuffer &) = delete;
    MappedBuffer &operator=(const MappedBuffer &) = delete;
    VkResult create(VkPhysicalDevice physicalDevice, VkDeviceSize size, VkBufferUsageFlags usage);
    const VkBuffer &handle() const { return buffer_; }
    void *contents() const { return contents_; }
    VkDeviceSize size() const { return size_; }

private:
    VkDevice device_;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    void *contents_ = nullptr;
    VkDeviceSize size_ = 0;
};

} // namespace ipr::vulkan
