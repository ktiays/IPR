//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/TextureSampling.h"

namespace ipr::vulkan {

TextureSampling::~TextureSampling() {
    for (auto sampler : samplers_) {
        vkDestroySampler(device_, sampler, nullptr);
    }
    vkDestroyDescriptorSetLayout(device_, layout_, nullptr);
}

VkResult TextureSampling::create() {
    if (layout_) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount = 1;
    layout.pBindings = &binding;
    VkDescriptorSetLayout candidateLayout = VK_NULL_HANDLE;
    auto result = vkCreateDescriptorSetLayout(device_, &layout, nullptr, &candidateLayout);
    if (result != VK_SUCCESS) {
        return result;
    }
    layout_ = candidateLayout;
    for (size_t index = 0; index < samplers_.size(); ++index) {
        VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sampler.minFilter = (index & 2) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        sampler.magFilter = (index & 1) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        sampler.mipmapMode = index >= 4 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        // A zero clamp forces magFilter even under minification. With nearest mip selection,
        // 0.25 admits minFilter while still selecting level zero (Vulkan spec, Samplers).
        sampler.maxLod = index >= 4 ? VK_LOD_CLAMP_NONE : 0.25f;
        VkSampler candidate = VK_NULL_HANDLE;
        result = vkCreateSampler(device_, &sampler, nullptr, &candidate);
        if (result != VK_SUCCESS) {
            return result;
        }
        samplers_[index] = candidate;
    }
    return VK_SUCCESS;
}

} // namespace ipr::vulkan
