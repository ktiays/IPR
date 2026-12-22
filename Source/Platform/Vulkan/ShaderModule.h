//
//  Created by ktiays on 2026/10/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <span>
#include <vulkan/vulkan.h>

namespace ipr::vulkan {

/// Owns a shader module while pipelines are created. Completed pipelines do not retain the
/// module; the device must remain valid through this object's lifetime. No code cache is owned.
class ShaderModule {
public:
    explicit ShaderModule(VkDevice device) : device_(device) {}
    ~ShaderModule();
    ShaderModule(const ShaderModule &) = delete;
    ShaderModule &operator=(const ShaderModule &) = delete;
    VkResult create(std::span<const uint32_t> code);
    VkShaderModule handle() const { return handle_; }

private:
    VkDevice device_;
    VkShaderModule handle_ = VK_NULL_HANDLE;
};

} // namespace ipr::vulkan
