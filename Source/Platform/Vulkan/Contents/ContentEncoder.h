//
//  Created by ktiays on 2026/11/17.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/EncodedContent.h"
#include "Vulkan/DescriptorArena.h"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace ipr::vulkan {

/// Arguments handed to a client encoder for one encoded content's render task (`ipr::EncodedContent`), matching Metal's and WebGPU's `ContentEncoderArguments`.
struct ContentEncoderArguments {
    /// Primary command buffer inside the active render pass: one color attachment of `format`, cleared to
    /// transparent black and stored, sample count one, no depth or stencil. The viewport and scissor cover
    /// the content's `width` x `height` pixels at the attachment's origin; the pooled attachment may be
    /// larger. The encoder binds its pipelines and descriptor sets and must not end the render pass.
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    DescriptorArena *descriptors = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    /// The content's parameter block, never null: empty before the client sets one.
    const EncodedContentParameters *parameters = nullptr;
    uint64_t parametersRevision = 0;
    /// Host-coherent copy of the block in a frame upload buffer bindable as a uniform or storage buffer at
    /// `parameterOffset` (aligned to `minUniformBufferOffsetAlignment` and `minStorageBufferOffsetAlignment`)
    /// for `parameterSize` bytes (the block's size rounded up to 16), or `VK_NULL_HANDLE` when empty.
    VkBuffer parameterBuffer = VK_NULL_HANDLE;
    VkDeviceSize parameterOffset = 0;
    VkDeviceSize parameterSize = 0;
};

/// Client drawing callback for `ipr::EncodedContent` on Vulkan.
struct ContentEncoder {
    std::function<void(const ContentEncoderArguments &arguments)> encode;
};

/// Creates a single-color-attachment `VkRenderPass` compatible with encoded-content render passes for `format`.
/// The caller owns the returned `VkRenderPass` and destroys it with `vkDestroyRenderPass`.
VkRenderPass createContentEncoderRenderPass(VkDevice device, VkFormat format);

/// Registers `encoder` for contents whose `EncodedContent::encoder()` is `identifier` on `device`.
void registerContentEncoder(VkDevice device, std::string identifier, ContentEncoder encoder);

/// Removes the registration of `identifier` on `device`; contents using it then draw as failed.
void unregisterContentEncoder(VkDevice device, const std::string &identifier);

/// Returns the encoder registered for `identifier` on `device`, or null.
std::shared_ptr<const ContentEncoder> contentEncoder(VkDevice device, const std::string &identifier);

} // namespace ipr::vulkan
