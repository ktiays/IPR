//
//  Created by ktiays on 2026/10/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/ShaderModule.h"
#include "Support/TestSupport.h"
#include <array>
#include <new>

namespace {

VkDevice const kDevice = reinterpret_cast<VkDevice>(uintptr_t(0x100));
VkShaderModule const kModule = reinterpret_cast<VkShaderModule>(uintptr_t(0x200));
VkShaderModule const kUndefinedOutput = reinterpret_cast<VkShaderModule>(uintptr_t(0x300));
// Mock input only; the device suite compiles and executes the production shaders.
constexpr std::array<uint32_t, 5> kCode{0x07230203, 0x00010000, 0, 1, 0};

struct NativeState {
    VkResult result_ = VK_SUCCESS;
    unsigned creates_ = 0;
    unsigned destroys_ = 0;
    bool live_ = false;
    bool invalidRelease_ = false;
};

NativeState state;

} // namespace

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkCreateShaderModule(
    VkDevice device,
    const VkShaderModuleCreateInfo *info,
    const VkAllocationCallbacks *allocator,
    VkShaderModule *output
) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(info->sType, VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    CHECK_EQUAL(info->pNext, nullptr);
    CHECK_EQUAL(info->flags, 0u);
    CHECK_EQUAL(info->pCode, kCode.data());
    CHECK_EQUAL(info->codeSize, sizeof(kCode));
    CHECK_EQUAL(allocator, nullptr);
    ++state.creates_;
    if (state.result_ == VK_SUCCESS) {
        CHECK_FALSE(state.live_);
        state.live_ = true;
        *output = kModule;
    } else {
        // A failed creation does not grant ownership even if the output was overwritten.
        *output = kUndefinedOutput;
    }
    return state.result_;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyShaderModule(
    VkDevice device,
    VkShaderModule module,
    const VkAllocationCallbacks *allocator
) {
    ++state.destroys_;
    if (device != kDevice || module != kModule || !state.live_ || allocator) {
        state.invalidRelease_ = true;
    }
    state.live_ = false;
}

} // extern "C"

namespace {

void emptyCodeNeverCallsTheDriver() {
    state = {};
    {
        ipr::vulkan::ShaderModule module(kDevice);
        CHECK_EQUAL(module.create({}), VK_ERROR_INITIALIZATION_FAILED);
        CHECK_EQUAL(module.handle(), VK_NULL_HANDLE);
    }
    CHECK_EQUAL(state.creates_, 0u);
    CHECK_EQUAL(state.destroys_, 0u);
}

void failedOutputsNeverBecomeOwned() {
    for (const auto result : {VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_UNKNOWN}) {
        state = {};
        state.result_ = result;
        {
            ipr::vulkan::ShaderModule module(kDevice);
            CHECK_EQUAL(module.create(kCode), result);
            CHECK_EQUAL(module.handle(), VK_NULL_HANDLE);
        }
        CHECK_EQUAL(state.creates_, 1u);
        CHECK_EQUAL(state.destroys_, 0u);
        CHECK_FALSE(state.invalidRelease_);
    }
}

void failedCreationCanRetry() {
    state = {};
    state.result_ = VK_ERROR_OUT_OF_HOST_MEMORY;
    {
        ipr::vulkan::ShaderModule module(kDevice);
        CHECK_EQUAL(module.create(kCode), VK_ERROR_OUT_OF_HOST_MEMORY);
        state.result_ = VK_SUCCESS;
        CHECK_EQUAL(module.create(kCode), VK_SUCCESS);
        CHECK_EQUAL(module.handle(), kModule);
    }
    CHECK_EQUAL(state.creates_, 2u);
    CHECK_EQUAL(state.destroys_, 1u);
    CHECK_FALSE(state.live_ || state.invalidRelease_);
}

void existingOwnershipSurvivesRepeatedInitialization() {
    state = {};
    {
        ipr::vulkan::ShaderModule module(kDevice);
        CHECK_EQUAL(module.create(kCode), VK_SUCCESS);
        CHECK_EQUAL(module.create(kCode), VK_ERROR_INITIALIZATION_FAILED);
        CHECK_EQUAL(module.create({}), VK_ERROR_INITIALIZATION_FAILED);
        CHECK_EQUAL(module.handle(), kModule);
        CHECK_EQUAL(state.creates_, 1u);
    }
    CHECK_EQUAL(state.destroys_, 1u);
    CHECK_FALSE(state.live_ || state.invalidRelease_);
}

void laterFailureReleasesOnlyEarlierSuccess() {
    state = {};
    {
        ipr::vulkan::ShaderModule vertex(kDevice);
        CHECK_EQUAL(vertex.create(kCode), VK_SUCCESS);
        ipr::vulkan::ShaderModule fragment(kDevice);
        state.result_ = VK_ERROR_OUT_OF_HOST_MEMORY;
        CHECK_EQUAL(fragment.create(kCode), VK_ERROR_OUT_OF_HOST_MEMORY);
        CHECK_EQUAL(fragment.handle(), VK_NULL_HANDLE);
    }
    CHECK_EQUAL(state.creates_, 2u);
    CHECK_EQUAL(state.destroys_, 1u);
    CHECK_FALSE(state.live_ || state.invalidRelease_);
}

void stackUnwindingReleasesTheModule() {
    state = {};
    try {
        ipr::vulkan::ShaderModule module(kDevice);
        CHECK_EQUAL(module.create(kCode), VK_SUCCESS);
        throw std::bad_alloc{};
    } catch (const std::bad_alloc &) {
    }
    CHECK_EQUAL(state.destroys_, 1u);
    CHECK_FALSE(state.live_ || state.invalidRelease_);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"Empty code makes no native calls", emptyCodeNeverCallsTheDriver},
        {"Failed shader output is never owned", failedOutputsNeverBecomeOwned},
        {"Failed shader creation can retry", failedCreationCanRetry},
        {"Repeated initialization preserves the module", existingOwnershipSurvivesRepeatedInitialization},
        {"Later failure releases only earlier success", laterFailureReleasesOnlyEarlierSuccess},
        {"Stack unwinding releases the module", stackUnwindingReleasesTheModule},
    });
}
