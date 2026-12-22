//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Vulkan/DescriptorArena.h"
#include "Vulkan/Device.h"
#include "Vulkan/Image.h"
#include "Vulkan/ShaderModule.h"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <unordered_map>

namespace ipr::vulkan {

/// Populates mip levels `[1, mipLevelCount)` from level 0 using `vkCmdBlitImage` when the format
/// supports linear blits, falling back to a 2x2 box-filter fragment pass for unfilterable float formats.
class MipmapGenerator {
public:
    explicit MipmapGenerator(Device &device);
    ~MipmapGenerator();

    MipmapGenerator(const MipmapGenerator &) = delete;
    MipmapGenerator &operator=(const MipmapGenerator &) = delete;

    bool encode(VkCommandBuffer commandBuffer, DescriptorArena &descriptors, Image &image);

private:
    struct FormatPipeline {
        VkRenderPass renderPass = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
    };

    bool ensureShaderResources();
    const FormatPipeline *pipelineForFormat(VkFormat format);
    bool encodeBlitChain(VkCommandBuffer commandBuffer, Image &image);
    bool encodeFragmentChain(VkCommandBuffer commandBuffer, DescriptorArena &descriptors, Image &image);

    Device &device_;
    ShaderModule vertexModule_;
    ShaderModule fragmentModule_;
    VkDescriptorSetLayout descriptorSetLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    std::unordered_map<uint32_t, FormatPipeline> pipelines_;
    bool initializedShaders_ = false;
};

} // namespace ipr::vulkan
