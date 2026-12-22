//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/MipmapGenerator.h"
#include <algorithm>
#include <span>

namespace ipr::vulkan {

namespace {

const uint32_t kMipmapVertSpv[] =
    #include "Shaders/Mipmap.vert.inc"
    ;

const uint32_t kMipmapFragSpv[] =
    #include "Shaders/Mipmap.frag.inc"
    ;

void transitionSingleMip(
    VkCommandBuffer commandBuffer,
    Image &image,
    uint32_t level,
    VkImageLayout newLayout,
    VkPipelineStageFlags dstStage,
    VkAccessFlags dstAccess,
    bool preservesContents
) {
    const Image::MipState current = image.mipState(level);
    const VkImageLayout oldLayout = preservesContents ? current.layout : VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = current.access;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image.image();
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = level;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(
        commandBuffer,
        current.stage,
        dstStage,
        0,
        0,
        nullptr,
        0,
        nullptr,
        1,
        &barrier
    );
    image.setMipState(level, {newLayout, dstStage, dstAccess});
}

} // namespace

MipmapGenerator::MipmapGenerator(Device &device)
    : device_(device),
      vertexModule_(device.device()),
      fragmentModule_(device.device()) {}

MipmapGenerator::~MipmapGenerator() {
    VkDevice vkDevice = device_.device();
    for (auto &[key, entry] : pipelines_) {
        if (entry.pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(vkDevice, entry.pipeline, nullptr);
        }
        if (entry.renderPass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(vkDevice, entry.renderPass, nullptr);
        }
    }
    if (pipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, pipelineLayout_, nullptr);
    }
    if (descriptorSetLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, descriptorSetLayout_, nullptr);
    }
}

bool MipmapGenerator::ensureShaderResources() {
    if (initializedShaders_) {
        return pipelineLayout_ != VK_NULL_HANDLE;
    }
    initializedShaders_ = true;
    if (vertexModule_.create(std::span<const uint32_t>(kMipmapVertSpv)) != VK_SUCCESS ||
        fragmentModule_.create(std::span<const uint32_t>(kMipmapFragSpv)) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo setLayoutInfo{};
    setLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setLayoutInfo.bindingCount = 1;
    setLayoutInfo.pBindings = &binding;
    if (vkCreateDescriptorSetLayout(device_.device(), &setLayoutInfo, nullptr, &descriptorSetLayout_) != VK_SUCCESS) {
        return false;
    }

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &descriptorSetLayout_;
    if (vkCreatePipelineLayout(device_.device(), &layoutInfo, nullptr, &pipelineLayout_) != VK_SUCCESS) {
        return false;
    }
    return true;
}

const MipmapGenerator::FormatPipeline *MipmapGenerator::pipelineForFormat(VkFormat format) {
    const uint32_t key = static_cast<uint32_t>(format);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return &found->second;
    }
    if (!ensureShaderResources()) {
        return nullptr;
    }

    VkAttachmentDescription attachment{};
    attachment.format = format;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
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

    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = 1;
    renderPassInfo.pAttachments = &attachment;
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;

    FormatPipeline entry{};
    if (vkCreateRenderPass(device_.device(), &renderPassInfo, nullptr, &entry.renderPass) != VK_SUCCESS) {
        return nullptr;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertexModule_.handle();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragmentModule_.handle();
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterization{};
    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_NONE;
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &blendAttachment;

    const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterization;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pColorBlendState = &colorBlend;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = pipelineLayout_;
    pipelineInfo.renderPass = entry.renderPass;
    pipelineInfo.subpass = 0;

    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &entry.pipeline) !=
        VK_SUCCESS) {
        vkDestroyRenderPass(device_.device(), entry.renderPass, nullptr);
        return nullptr;
    }

    auto [inserted, _] = pipelines_.emplace(key, entry);
    return &inserted->second;
}

bool MipmapGenerator::encode(VkCommandBuffer commandBuffer, DescriptorArena &descriptors, Image &image) {
    if (image.mipLevelCount() < 2) {
        return true;
    }
    constexpr VkImageUsageFlags kTransferMask = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (device_.capabilities().supportsLinearBlit(image.format()) &&
        (image.usage() & kTransferMask) == kTransferMask) {
        return encodeBlitChain(commandBuffer, image);
    }
    return encodeFragmentChain(commandBuffer, descriptors, image);
}

bool MipmapGenerator::encodeBlitChain(VkCommandBuffer commandBuffer, Image &image) {
    transitionSingleMip(
        commandBuffer,
        image,
        0,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_TRANSFER_READ_BIT,
        true
    );

    int32_t srcWidth = static_cast<int32_t>(image.width());
    int32_t srcHeight = static_cast<int32_t>(image.height());
    for (uint32_t level = 1; level < image.mipLevelCount(); ++level) {
        const int32_t dstWidth = std::max(1, srcWidth >> 1);
        const int32_t dstHeight = std::max(1, srcHeight >> 1);

        transitionSingleMip(
            commandBuffer,
            image,
            level,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            false
        );

        VkImageBlit blit{};
        blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.srcSubresource.mipLevel = level - 1;
        blit.srcSubresource.baseArrayLayer = 0;
        blit.srcSubresource.layerCount = 1;
        blit.srcOffsets[1] = {srcWidth, srcHeight, 1};
        blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.dstSubresource.mipLevel = level;
        blit.dstSubresource.baseArrayLayer = 0;
        blit.dstSubresource.layerCount = 1;
        blit.dstOffsets[1] = {dstWidth, dstHeight, 1};

        vkCmdBlitImage(
            commandBuffer,
            image.image(),
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            image.image(),
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1,
            &blit,
            VK_FILTER_LINEAR
        );

        transitionSingleMip(
            commandBuffer,
            image,
            level,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_READ_BIT,
            true
        );

        srcWidth = dstWidth;
        srcHeight = dstHeight;
    }
    return true;
}

bool MipmapGenerator::encodeFragmentChain(
    VkCommandBuffer commandBuffer,
    DescriptorArena &descriptors,
    Image &image
) {
    constexpr VkImageUsageFlags kRenderMask = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if ((image.usage() & kRenderMask) != kRenderMask) {
        return false;
    }
    const FormatPipeline *formatPipeline = pipelineForFormat(image.format());
    if (!formatPipeline) {
        return false;
    }

    transitionSingleMip(
        commandBuffer,
        image,
        0,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_ACCESS_SHADER_READ_BIT,
        true
    );

    const VkSampler nearestSampler = device_.sampler(
        VK_FILTER_NEAREST,
        VK_FILTER_NEAREST,
        VK_SAMPLER_MIPMAP_MODE_NEAREST,
        true
    );

    uint32_t dstWidth = image.width();
    uint32_t dstHeight = image.height();
    for (uint32_t level = 1; level < image.mipLevelCount(); ++level) {
        dstWidth = std::max(1u, dstWidth >> 1);
        dstHeight = std::max(1u, dstHeight >> 1);

        transitionSingleMip(
            commandBuffer,
            image,
            level,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            false
        );

        const VkImageView targetView = image.mipView(level);
        const VkImageView sourceView = image.mipView(level - 1);
        if (targetView == VK_NULL_HANDLE || sourceView == VK_NULL_HANDLE) {
            return false;
        }

        VkFramebuffer framebuffer = image.framebuffer(formatPipeline->renderPass, level);
        if (framebuffer == VK_NULL_HANDLE) {
            return false;
        }

        VkDescriptorSet set = descriptors.allocate(
            descriptorSetLayout_,
            {DescriptorBinding::combinedImageSampler(0, sourceView, nearestSampler)}
        );
        if (set == VK_NULL_HANDLE) {
            return false;
        }

        VkRenderPassBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        beginInfo.renderPass = formatPipeline->renderPass;
        beginInfo.framebuffer = framebuffer;
        beginInfo.renderArea.extent = {dstWidth, dstHeight};

        vkCmdBeginRenderPass(commandBuffer, &beginInfo, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, formatPipeline->pipeline);
        vkCmdBindDescriptorSets(
            commandBuffer,
            VK_PIPELINE_BIND_POINT_GRAPHICS,
            pipelineLayout_,
            0,
            1,
            &set,
            0,
            nullptr
        );
        VkViewport viewport{0.0f, 0.0f, static_cast<float>(dstWidth), static_cast<float>(dstHeight), 0.0f, 1.0f};
        VkRect2D scissor{{0, 0}, {dstWidth, dstHeight}};
        vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
        vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
        vkCmdDraw(commandBuffer, 3, 1, 0, 0);
        vkCmdEndRenderPass(commandBuffer);

        transitionSingleMip(
            commandBuffer,
            image,
            level,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT,
            true
        );
    }
    return true;
}

} // namespace ipr::vulkan
