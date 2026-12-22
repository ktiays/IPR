//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/TextureSampling.h"
#include "Support/TestSupport.h"
#include <array>
#include <memory>

namespace {
VkDevice const kDevice = reinterpret_cast<VkDevice>(uintptr_t(0x100));
std::array<bool, 7> live;
std::array<VkSamplerCreateInfo, 6> samplerInfos;
unsigned creates;
unsigned failureIndex;
bool invalidRelease;

template <typename T> T handle(unsigned index) {
    return reinterpret_cast<T>(uintptr_t(index + 1));
}

void release(VkDevice device, uintptr_t value) {
    if (!value) {
        return;
    }
    if (device != kDevice || value > live.size() || !live[value - 1]) {
        invalidRelease = true;
        return;
    }
    live[value - 1] = false;
}

void reset(unsigned failure) {
    live.fill(false);
    samplerInfos = {};
    creates = 0;
    failureIndex = failure;
    invalidRelease = false;
}
} // namespace

extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo *info, const VkAllocationCallbacks *, VkDescriptorSetLayout *layout) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(info->bindingCount, 1u);
    CHECK_EQUAL(info->pBindings->binding, 0u);
    CHECK_EQUAL(info->pBindings->descriptorCount, 1u);
    CHECK_EQUAL(info->pBindings->descriptorType, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    CHECK_EQUAL(info->pBindings->stageFlags, VK_SHADER_STAGE_FRAGMENT_BIT);
    CHECK_EQUAL(info->pBindings->pImmutableSamplers, nullptr);
    *layout = handle<VkDescriptorSetLayout>(0);
    live[0] = creates++ != failureIndex;
    return live[0] ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(VkDevice device, const VkSamplerCreateInfo *info, const VkAllocationCallbacks *, VkSampler *sampler) {
    CHECK_EQUAL(device, kDevice);
    CHECK(live[0]);
    CHECK_LESS(creates, live.size());
    samplerInfos[creates - 1] = *info;
    *sampler = handle<VkSampler>(creates);
    const bool succeeds = creates != failureIndex;
    live[creates++] = succeeds;
    return succeeds ? VK_SUCCESS : VK_ERROR_OUT_OF_DEVICE_MEMORY;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySampler(VkDevice device, VkSampler sampler, const VkAllocationCallbacks *) {
    release(device, reinterpret_cast<uintptr_t>(sampler));
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice device, VkDescriptorSetLayout layout, const VkAllocationCallbacks *) {
    release(device, reinterpret_cast<uintptr_t>(layout));
}
}

namespace {
void partialCreationOwnsOnlySuccessfulHandles() {
    for (unsigned failure = 0; failure <= 7; ++failure) {
        reset(failure);
        auto sampling = std::make_unique<ipr::vulkan::TextureSampling>(kDevice);
        const auto expected = failure == 0 ? VK_ERROR_OUT_OF_HOST_MEMORY :
            failure < 7 ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;
        CHECK_EQUAL(sampling->create(), expected);
        CHECK_EQUAL(creates, failure < 7 ? failure + 1 : 7);
        CHECK_EQUAL(sampling->layout(), failure == 0 ? VK_NULL_HANDLE : handle<VkDescriptorSetLayout>(0));
        for (unsigned index = 0; index < 6; ++index) {
            CHECK_EQUAL(sampling->samplers()[index], index + 1 < failure ? handle<VkSampler>(index + 1) : VK_NULL_HANDLE);
        }
        if (failure > 0) {
            CHECK_EQUAL(sampling->create(), VK_ERROR_INITIALIZATION_FAILED);
            CHECK_EQUAL(creates, failure < 7 ? failure + 1 : 7);
        }
        sampling.reset();
        CHECK_FALSE(invalidRelease);
        for (bool owned : live) {
            CHECK_FALSE(owned);
        }
    }
}

void samplingCombinationsPreserveBaseLevelMinification() {
    reset(7);
    ipr::vulkan::TextureSampling sampling(kDevice);
    CHECK_EQUAL(sampling.create(), VK_SUCCESS);
    constexpr std::array<VkFilter, 6> kMin{VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_FILTER_LINEAR, VK_FILTER_LINEAR};
    constexpr std::array<VkFilter, 6> kMag{VK_FILTER_LINEAR, VK_FILTER_NEAREST, VK_FILTER_LINEAR, VK_FILTER_NEAREST, VK_FILTER_LINEAR, VK_FILTER_NEAREST};
    for (unsigned index = 0; index < 6; ++index) {
        const auto &info = samplerInfos[index];
        CHECK_EQUAL(info.minFilter, kMin[index]);
        CHECK_EQUAL(info.magFilter, kMag[index]);
        CHECK_EQUAL(info.mipmapMode, index >= 4 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST);
        CHECK_EQUAL(info.minLod, 0.f);
        CHECK_EQUAL(info.maxLod, index >= 4 ? VK_LOD_CLAMP_NONE : 0.25f);
        CHECK_EQUAL(info.addressModeU, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        CHECK_EQUAL(info.addressModeV, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        CHECK_EQUAL(info.addressModeW, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        CHECK_FALSE(info.anisotropyEnable);
        CHECK_FALSE(info.compareEnable);
        CHECK_FALSE(info.unnormalizedCoordinates);
        CHECK_EQUAL(info.mipLodBias, 0.f);
    }
}
} // namespace

int main() {
    return iprtest::runTests({
        {"Partial sampler initialization preserves ownership", partialCreationOwnsOnlySuccessfulHandles},
        {"Sampling combinations preserve minification and mip selection", samplingCombinationsPreserveBaseLevelMinification},
    });
}
