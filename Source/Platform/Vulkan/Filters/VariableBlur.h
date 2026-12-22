//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/BackdropGroup.h"
#include "Rendering/VariableBlurRender.h"
#include "Vulkan/Filters/BlurPassEncoder.h"
#include "Vulkan/Filters/FilterPipelines.h"
#include <vulkan/vulkan.h>
#include <array>
#include <optional>
#include <string>
#include <unordered_map>

namespace ipr::vulkan {

/// Source specification for level 0 of a variable-blur or glass mip chain.
struct VariableBlurChainSource {
    rendering::SurfaceRef input;
    InputRegionData region;
    bool mirrored = false;
    std::array<float, 2> clampMin{};
    std::array<float, 2> clampMax{};
};

/// Compute mip-chain builders and fragment draw pipeline for variable blur and glass (`Shaders/VariableBlur*`).
class VariableBlurPipelines {
public:
    VariableBlurPipelines(Device &device, FrameEncoder &encoder);
    ~VariableBlurPipelines();

    VariableBlurPipelines(const VariableBlurPipelines &) = delete;
    VariableBlurPipelines &operator=(const VariableBlurPipelines &) = delete;

    static VkFormat chainFormat(VkFormat destinationFormat, const DeviceCapabilities &capabilities);

    void prepare(VkFormat format) {
        const VkFormat chain = chainFormat(format, device_.capabilities());
        if (chain != VK_FORMAT_UNDEFINED) {
            kernelPipeline(Kernel::copy, chain);
            kernelPipeline(Kernel::mirrorCopy, chain);
            kernelPipeline(Kernel::downsample, chain);
        }
        drawPipeline(format);
    }

    std::optional<rendering::BackdropChain> buildChain(
        BlurContext &context,
        const VariableBlurChainSource &source,
        const rendering::VariableBlurChain &layout,
        VkFormat destinationFormat,
        std::string &failure
    );

    rendering::SurfaceRef draw(
        BlurContext &context,
        const rendering::VariableBlurDraw &draw,
        size_t width,
        size_t height,
        double renderScale,
        std::string &failure
    );

private:
    enum class Kernel : uint32_t {
        copy = 0,
        mirrorCopy = 1,
        downsample = 2,
    };

    bool ensureInitialized();
    VkPipeline kernelPipeline(Kernel kind, VkFormat storageFormat);
    VkPipeline drawPipeline(VkFormat format);

    Device &device_;
    FrameEncoder &encoder_;
    bool initialized_ = false;
    ShaderModule copy8_;
    ShaderModule copy16F_;
    ShaderModule mirror8_;
    ShaderModule mirror16F_;
    ShaderModule downsample8_;
    ShaderModule downsample16F_;
    ShaderModule drawVert_;
    ShaderModule drawFrag_;
    VkDescriptorSetLayout kernelLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout kernelPipelineLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout drawLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout drawPipelineLayout_ = VK_NULL_HANDLE;
    std::unordered_map<uint64_t, VkPipeline> kernels_;
    std::unordered_map<uint64_t, VkPipeline> draws_;
};

} // namespace ipr::vulkan
