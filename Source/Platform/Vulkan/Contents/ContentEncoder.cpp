//
//  Created by ktiays on 2026/11/17.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Contents/ContentEncoder.h"
#include <map>
#include <mutex>
#include <utility>

namespace ipr::vulkan {

namespace {

struct ContentEncoders {
    std::mutex mutex;
    std::map<std::pair<VkDevice, std::string>, std::shared_ptr<const ContentEncoder>> encoders;
};

ContentEncoders &contentEncoders() {
    static ContentEncoders *encoders = new ContentEncoders();
    return *encoders;
}

} // namespace

VkRenderPass createContentEncoderRenderPass(VkDevice device, VkFormat format) {
    if (device == VK_NULL_HANDLE || format == VK_FORMAT_UNDEFINED) {
        return VK_NULL_HANDLE;
    }
    VkAttachmentDescription attachment{};
    attachment.format = format;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorRef{};
    colorRef.attachment = 0;
    colorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;

    VkRenderPassCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    info.attachmentCount = 1;
    info.pAttachments = &attachment;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;

    VkRenderPass created = VK_NULL_HANDLE;
    if (vkCreateRenderPass(device, &info, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return created;
}

void registerContentEncoder(VkDevice device, std::string identifier, ContentEncoder encoder) {
    if (device == VK_NULL_HANDLE || !encoder.encode) {
        return;
    }
    auto &registry = contentEncoders();
    std::lock_guard<std::mutex> lock(registry.mutex);
    registry.encoders[{device, std::move(identifier)}] =
        std::make_shared<const ContentEncoder>(std::move(encoder));
}

void unregisterContentEncoder(VkDevice device, const std::string &identifier) {
    auto &registry = contentEncoders();
    std::lock_guard<std::mutex> lock(registry.mutex);
    registry.encoders.erase({device, identifier});
}

std::shared_ptr<const ContentEncoder> contentEncoder(VkDevice device, const std::string &identifier) {
    if (device == VK_NULL_HANDLE) {
        return nullptr;
    }
    auto &registry = contentEncoders();
    std::lock_guard<std::mutex> lock(registry.mutex);
    const auto found = registry.encoders.find({device, identifier});
    return found != registry.encoders.end() ? found->second : nullptr;
}

} // namespace ipr::vulkan
