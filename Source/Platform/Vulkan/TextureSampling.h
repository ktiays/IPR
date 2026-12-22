//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <vulkan/vulkan.h>
#include <array>

namespace ipr::vulkan {

/// Device-owned texture sampling state. Keep alive until all referencing draws complete,
/// and destroy before the device. Handles returned by the accessors are borrowed.
class TextureSampling {
public:
    explicit TextureSampling(VkDevice device) : device_(device) {}
    ~TextureSampling();
    TextureSampling(const TextureSampling &) = delete;
    TextureSampling &operator=(const TextureSampling &) = delete;
    VkResult create();
    VkDescriptorSetLayout layout() const { return layout_; }
    const std::array<VkSampler, 6> &samplers() const { return samplers_; }

private:
    VkDevice device_;
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    std::array<VkSampler, 6> samplers_{};
};

} // namespace ipr::vulkan
