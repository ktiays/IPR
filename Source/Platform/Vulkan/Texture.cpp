//
//  Created by ktiays on 2026/10/3.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Texture.h"
#include <algorithm>

namespace ipr::vulkan {

Texture::~Texture() {
    needsUpload_ = false;
    releaseUploadStorage();
    vkDestroyFramebuffer(device_, framebuffer_, nullptr);
    vkDestroyDescriptorPool(device_, descriptorPool_, nullptr);
    vkDestroyImageView(device_, view_, nullptr);
    vkDestroyImage(device_, image_, nullptr);
    vkFreeMemory(device_, memory_, nullptr);
}

void Texture::releaseUploadStorage() {
    if (needsUpload_) {
        return;
    }
    vkDestroyBuffer(device_, uploadBuffer_, nullptr);
    vkFreeMemory(device_, uploadMemory_, nullptr);
    uploadBuffer_ = VK_NULL_HANDLE;
    uploadMemory_ = VK_NULL_HANDLE;
}

void Texture::encodeUpload(VkCommandBuffer commandBuffer) const {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image_;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels_, 0, 1};
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {width_, height_, 1};
    vkCmdCopyBufferToImage(commandBuffer, uploadBuffer_, image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    uint32_t width = width_, height = height_;
    barrier.subresourceRange.levelCount = 1;
    for (uint32_t level = 1; level < mipLevels_; ++level) {
        barrier.subresourceRange.baseMipLevel = level - 1;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, nullptr, 0, nullptr, 1, &barrier);
        const uint32_t nextWidth = std::max(1u, width / 2);
        const uint32_t nextHeight = std::max(1u, height / 2);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
        blit.srcOffsets[1] = {int32_t(width), int32_t(height), 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        blit.dstOffsets[1] = {int32_t(nextWidth), int32_t(nextHeight), 1};
        vkCmdBlitImage(commandBuffer, image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            0, 0, nullptr, 0, nullptr, 1, &barrier);
        width = nextWidth;
        height = nextHeight;
    }
    barrier.subresourceRange.baseMipLevel = mipLevels_ - 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &barrier);
}

VkResult Texture::createDescriptors(VkDescriptorSetLayout layout, const std::array<VkSampler, 6> &samplers) {
    if (descriptorPool_ || !view_ || !layout || !(usage_ & VK_IMAGE_USAGE_SAMPLED_BIT)) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const uint32_t count = uint32_t(descriptors_.size());
    VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = count;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &poolSize;
    VkDescriptorPool candidate = VK_NULL_HANDLE;
    VkResult result = vkCreateDescriptorPool(device_, &pool, nullptr, &candidate);
    if (result != VK_SUCCESS) {
        return result;
    }
    descriptorPool_ = candidate;
    std::array<VkDescriptorSetLayout, 6> layouts;
    layouts.fill(layout);
    VkDescriptorSetAllocateInfo descriptors{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    descriptors.descriptorPool = descriptorPool_;
    descriptors.descriptorSetCount = count;
    descriptors.pSetLayouts = layouts.data();
    result = vkAllocateDescriptorSets(device_, &descriptors, descriptors_.data());
    if (result != VK_SUCCESS) {
        return result;
    }
    for (size_t index = 0; index < samplers.size(); ++index) {
        // Float32 distance fields use texelFetch and explicit interpolation in every
        // consumer. Their descriptors must not require optional hardware linear filtering.
        const size_t samplerIndex = format_ == VK_FORMAT_R32G32B32A32_SFLOAT ? 3 : index;
        VkDescriptorImageInfo source{samplers[samplerIndex], view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = descriptors_[index];
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &source;
        vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    }
    return VK_SUCCESS;
}


} // namespace ipr::vulkan
