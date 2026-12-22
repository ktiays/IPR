//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <vulkan/vulkan.h>

namespace ipr::vulkan {

/// Native command storage for one in-flight frame. The owner must finish pending GPU work
/// before destruction and serialize access. This object does not schedule or submit work.
class FrameCommands {
public:
    explicit FrameCommands(VkDevice device) : device_(device) {}
    ~FrameCommands();
    FrameCommands(const FrameCommands &) = delete;
    FrameCommands &operator=(const FrameCommands &) = delete;
    VkResult create(uint32_t queueFamily);
    const VkCommandBuffer &buffer() const { return buffer_; }
    const VkFence &completionFence() const { return completionFence_; }
    const VkSemaphore &imageAcquired() const { return imageAcquired_; }

private:
    VkDevice device_;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer buffer_ = VK_NULL_HANDLE;
    VkFence completionFence_ = VK_NULL_HANDLE;
    VkSemaphore imageAcquired_ = VK_NULL_HANDLE;
};

} // namespace ipr::vulkan
