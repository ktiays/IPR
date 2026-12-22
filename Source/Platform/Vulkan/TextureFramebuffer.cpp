//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Texture.h"

namespace ipr::vulkan {

VkResult Texture::createFramebuffer(VkRenderPass renderPass) {
    // A framebuffer attachment view must select one mip level. Uploaded mip chains use
    // their full-chain view for sampling and cannot be attached through this entry point.
    if (!renderPass || !view_ || !width_ || !height_ || mipLevels_ != 1 || framebuffer_ ||
        !(usage_ & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = renderPass;
    info.attachmentCount = 1;
    info.pAttachments = &view_;
    info.width = width_;
    info.height = height_;
    info.layers = 1;
    VkFramebuffer candidate = VK_NULL_HANDLE;
    const auto result = vkCreateFramebuffer(device_, &info, nullptr, &candidate);
    if (result == VK_SUCCESS) {
        framebuffer_ = candidate;
    }
    return result;
}

} // namespace ipr::vulkan
