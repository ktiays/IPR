//
//  Created by ktiays on 2026/10/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/ShaderModule.h"

namespace ipr::vulkan {

ShaderModule::~ShaderModule() {
    if (handle_) {
        vkDestroyShaderModule(device_, handle_, nullptr);
    }
}

VkResult ShaderModule::create(std::span<const uint32_t> code) {
    if (handle_ || code.empty()) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = code.size_bytes();
    info.pCode = code.data();
    VkShaderModule candidate = VK_NULL_HANDLE;
    const auto result = vkCreateShaderModule(device_, &info, nullptr, &candidate);
    if (result == VK_SUCCESS) {
        handle_ = candidate;
    }
    return result;
}

} // namespace ipr::vulkan
