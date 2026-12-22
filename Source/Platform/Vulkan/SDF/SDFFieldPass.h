//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SDFDraw.h"
#include "Vulkan/Filters/BlurPassEncoder.h"
#include "Vulkan/ShaderModule.h"
#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ipr::vulkan {

struct SDFEffectOperationData {
    uint32_t kind = 0;
    std::vector<uint8_t> uniforms;
};

std::vector<SDFEffectOperationData> sdfEffectOperations(const rendering::SDFEffectDraws &draws);

/// Executes SDF field rasterization (`Shaders/SDFElement.*`) and full-screen SDF effects (`Shaders/SDFEffect.*`).
class SDFFieldPipelines {
public:
    SDFFieldPipelines(Device &device, FrameEncoder &encoder);
    ~SDFFieldPipelines();

    SDFFieldPipelines(const SDFFieldPipelines &) = delete;
    SDFFieldPipelines &operator=(const SDFFieldPipelines &) = delete;

    void prepare(VkFormat format) {
        elementPipeline(ElementFragment::write);
        if (device_.capabilities().supportsRasterizationOrderColorAttachmentAccess) {
            elementPipeline(ElementFragment::writeInput);
            elementPipeline(ElementFragment::unionInput);
            elementPipeline(ElementFragment::subtractionInput);
        } else {
            elementPipeline(ElementFragment::unionTexture);
            elementPipeline(ElementFragment::subtractionTexture);
        }
        for (uint32_t kind = 0; kind < 4; ++kind) {
            effectPipeline(kind, format, false);
            effectPipeline(kind, format, true);
        }
    }

    bool drawField(
        BlurContext &context,
        const rendering::SDFFieldDraw &draw,
        const rendering::SurfaceRef &target,
        std::string &failure
    );

    rendering::SurfaceRef drawEffect(
        BlurContext &context,
        const rendering::SDFEffectDraws &draws,
        const rendering::RenderContent &field,
        const std::array<uint32_t, 4> &scissor,
        size_t width,
        size_t height,
        VkImageView placeholder,
        std::string &failure
    );

private:
    enum class ElementFragment : uint32_t {
        write,
        unionTexture,
        subtractionTexture,
        writeInput,
        unionInput,
        subtractionInput,
    };

    bool ensureInitialized();
    VkPipeline elementPipeline(ElementFragment fragment);
    VkPipeline effectPipeline(uint32_t kind, VkFormat format, bool blends);

    Device &device_;
    FrameEncoder &encoder_;
    bool initialized_ = false;
    ShaderModule elementVert_;
    ShaderModule elementWriteFrag_;
    ShaderModule elementBlendFrag_;
    ShaderModule elementInputFrag_;
    ShaderModule effectVert_;
    std::array<ShaderModule, 4> effectFrags_;

    VkDescriptorSetLayout writeLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout readLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout inputLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout effectLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout writePipelineLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout readPipelineLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout inputPipelineLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout effectPipelineLayout_ = VK_NULL_HANDLE;
    std::unordered_map<uint64_t, VkPipeline> pipelines_;
};

} // namespace ipr::vulkan
