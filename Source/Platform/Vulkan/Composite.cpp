//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Composite.h"
#include "Diagnostics/Diagnostics.h"
#include "Rendering/GradientDraw.h"
#include "Rendering/HalfPrecision.h"
#include "Rendering/RasterGeometry.h"
#include "Rendering/Shadow/ShadowDraw.h"
#include "Vulkan/MappedBuffer.h"
#include "Vulkan/PixelFormat.h"
#include "Vulkan/SDF/SDFFieldPass.h"
#include "Vulkan/SDF/SDFUniforms.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <span>

namespace ipr::vulkan {

using rendering::CompositeVariant;

namespace {

const uint32_t kCompositeVertSpv[] =
    #include "Shaders/Composite.vert.inc"
    ;

const uint32_t kCompositeFragSpv[] =
    #include "Shaders/Composite.frag.inc"
    ;

const uint32_t kShadowMeshVertSpv[] =
    #include "Shaders/ShadowMesh.vert.inc"
    ;

const uint32_t kShadowCompositeFragSpv[] =
    #include "Shaders/ShadowComposite.frag.inc"
    ;

const uint32_t kShadowMeshCompositeFragSpv[] =
    #include "Shaders/ShadowMeshComposite.frag.inc"
    ;

const uint32_t kCompositeColorMatrixFragSpv[] =
    #include "Shaders/CompositeColorMatrix.frag.inc"
    ;

const uint32_t kCompositeGradientFragSpv[] =
    #include "Shaders/CompositeGradient.frag.inc"
    ;

const uint32_t kCompositeMaskFragSpv[] =
    #include "Shaders/CompositeMask.frag.inc"
    ;

const uint32_t kCompositeSDFEffect0Spv[] =
    #include "Shaders/CompositeSDFEffect0.frag.inc"
    ;

const uint32_t kCompositeSDFEffect1Spv[] =
    #include "Shaders/CompositeSDFEffect1.frag.inc"
    ;

const uint32_t kCompositeSDFEffect2Spv[] =
    #include "Shaders/CompositeSDFEffect2.frag.inc"
    ;

const uint32_t kCompositeSDFEffect3Spv[] =
    #include "Shaders/CompositeSDFEffect3.frag.inc"
    ;

uint64_t pipelineKey(
    VkFormat format,
    CompositingMode mode,
    CompositeVariant variant,
    bool solid,
    bool opaque,
    bool mipmapped,
    RenderPassMode passMode
) {
    const uint64_t mipBit = (!solid && mipmapped) ? 128ull : 0ull;
    const uint64_t kind = opaque
        ? ((64ull + (solid ? 1ull : 0ull)) | mipBit)
        : (((static_cast<uint64_t>(mode) * rendering::kCompositeVariantCount + static_cast<uint64_t>(variant)) * 2ull +
            (solid ? 1ull : 0ull)) |
           mipBit);
    return (static_cast<uint64_t>(passMode) << 48) | (static_cast<uint64_t>(format) << 10) | kind;
}

void fillColorBlendState(
    VkPipelineColorBlendStateCreateInfo &colorBlend,
    VkPipelineColorBlendAttachmentState (&attachments)[2],
    const VkPipelineColorBlendAttachmentState &primary,
    RenderPassMode passMode
) {
    attachments[0] = primary;
    attachments[1] = {};
    attachments[1].blendEnable = VK_FALSE;
    attachments[1].colorWriteMask = 0;
    colorBlend = {};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    if (passMode != RenderPassMode::standard) {
        #if defined( VK_EXT_rasterization_order_attachment_access )
        colorBlend.flags = VK_PIPELINE_COLOR_BLEND_STATE_CREATE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_BIT_EXT;
        #endif
    }
    colorBlend.attachmentCount = passMode == RenderPassMode::cornerMaskAttachment ? 2u : 1u;
    colorBlend.pAttachments = attachments;
}

std::array<float, 4> floats(double a, double b, double c, double d) {
    return {
        static_cast<float>(a),
        static_cast<float>(b),
        static_cast<float>(c),
        static_cast<float>(d)
    };
}

size_t alignUp(size_t value, size_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

void fillInstanceAttributes(
    VkVertexInputAttributeDescription (&attributes)[11],
    uint32_t binding
) {
    const auto setAttribute = [&](uint32_t location, VkFormat format, uint32_t offset) {
        attributes[location].location = location;
        attributes[location].binding = binding;
        attributes[location].format = format;
        attributes[location].offset = offset;
    };
    setAttribute(0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(CompositeInstanceData, atlasRect));
    setAttribute(1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(CompositeInstanceData, sampleRect));
    setAttribute(2, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(CompositeInstanceData, positionRect));
    setAttribute(3, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(CompositeInstanceData, pieceRect));
    setAttribute(4, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(CompositeInstanceData, pixelMap));
    setAttribute(5, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(CompositeInstanceData, edgeCoverage));
    setAttribute(6, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(CompositeInstanceData, tint));
    setAttribute(7, VK_FORMAT_R32G32_SFLOAT, offsetof(CompositeInstanceData, localSize));
    setAttribute(8, VK_FORMAT_R32_SFLOAT, offsetof(CompositeInstanceData, opacity));
    setAttribute(9, VK_FORMAT_R32_UINT, offsetof(CompositeInstanceData, clipOffset));
    setAttribute(10, VK_FORMAT_R32_UINT, offsetof(CompositeInstanceData, clipCount));
}

VkPipelineColorBlendAttachmentState compositeBlendAttachment(CompositingMode mode, bool opaque) {
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (!opaque) {
        blend.blendEnable = VK_TRUE;
        blend.colorBlendOp = VK_BLEND_OP_ADD;
        blend.alphaBlendOp = VK_BLEND_OP_ADD;
        switch (mode) {
            case CompositingMode::SourceOver:
                blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
                blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                break;
            case CompositingMode::DestinationOut:
                blend.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
                blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
                blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                break;
            case CompositingMode::DestinationIn:
                blend.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
                blend.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
                blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                break;
            case CompositingMode::Multiply:
                blend.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
                blend.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
                blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_DST_ALPHA;
                blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
                break;
        }
    }
    return blend;
}

bool createDescriptorSetLayout(
    VkDevice device,
    std::span<const VkDescriptorSetLayoutBinding> bindings,
    VkDescriptorSetLayout &outLayout
) {
    VkDescriptorSetLayoutCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.bindingCount = static_cast<uint32_t>(bindings.size());
    info.pBindings = bindings.data();
    return vkCreateDescriptorSetLayout(device, &info, nullptr, &outLayout) == VK_SUCCESS;
}

bool createTwoSetPipelineLayout(
    VkDevice device,
    VkDescriptorSetLayout set0,
    VkDescriptorSetLayout set1,
    VkPipelineLayout &outLayout
) {
    const VkDescriptorSetLayout setLayouts[2] = {set0, set1};
    VkPipelineLayoutCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    info.setLayoutCount = 2;
    info.pSetLayouts = setLayouts;
    return vkCreatePipelineLayout(device, &info, nullptr, &outLayout) == VK_SUCCESS;
}

} // namespace

RoundedClipData roundedClipData(
    const rendering::RoundedClip &clip,
    double divisorX,
    double divisorY
) {
    RoundedClipData data{};
    data.bounds = floats(clip.center.x, clip.center.y, clip.halfSize.width, clip.halfSize.height);
    data.radii = floats(
        clip.radii.topLeft,
        clip.radii.bottomLeft,
        clip.radii.bottomRight,
        clip.radii.topRight
    );
    data.blendX = floats(clip.blend[0].x, clip.blend[1].x, clip.blend[2].x, clip.blend[3].x);
    data.blendY = floats(clip.blend[0].y, clip.blend[1].y, clip.blend[2].y, clip.blend[3].y);
    data.continuous = clip.curve == CornerCurve::Continuous ? 1u : 0u;
    data.maskRegionCount = clip.maskRegionCount;
    data.scale = {
        static_cast<float>(clip.scale.width / divisorX),
        static_cast<float>(clip.scale.height / divisorY)
    };
    for (size_t index = 0; index < clip.maskRegionCount; ++index) {
        const Rect &region = clip.maskRegions[index];
        data.maskRegions[index] = floats(
            region.origin.x,
            region.origin.y,
            region.origin.x + region.size.width,
            region.origin.y + region.size.height
        );
    }
    return data;
}

CompositePipelines::CompositePipelines(Device &device, FrameEncoder &encoder)
    : device_(device),
      encoder_(encoder),
      compositeVert_(device.device()),
      compositeFrag_(device.device()),
      shadowMeshVert_(device.device()),
      shadowFrag_(device.device()),
      shadowMeshFrag_(device.device()),
      colorMatrixFrag_(device.device()),
      gradientFrag_(device.device()),
      maskFrag_(device.device()),
      sdfEffectFrags_{
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device())
      } {}

CompositePipelines::~CompositePipelines() {
    VkDevice vkDevice = device_.device();
    const auto destroyPipelines = [&](auto &map) {
        for (auto &[key, handle] : map) {
            if (handle != VK_NULL_HANDLE) {
                vkDestroyPipeline(vkDevice, handle, nullptr);
            }
        }
        map.clear();
    };
    destroyPipelines(pipelines_);
    destroyPipelines(shadowPipelines_);
    destroyPipelines(colorMatrixPipelines_);
    destroyPipelines(gradientPipelines_);
    destroyPipelines(maskPipelines_);
    destroyPipelines(sdfEffectPipelines_);

    if (gaussianSampler_ != VK_NULL_HANDLE) {
        vkDestroySampler(vkDevice, gaussianSampler_, nullptr);
    }
    if (repeatingSampler_ != VK_NULL_HANDLE) {
        vkDestroySampler(vkDevice, repeatingSampler_, nullptr);
    }
    for (uint32_t kind = 0; kind < 4; ++kind) {
        if (sdfEffectPipelineLayouts_[kind] != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(vkDevice, sdfEffectPipelineLayouts_[kind], nullptr);
        }
        if (sdfEffectSourceLayouts_[kind] != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(vkDevice, sdfEffectSourceLayouts_[kind], nullptr);
        }
    }
    if (maskPipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, maskPipelineLayout_, nullptr);
    }
    if (maskSourceLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, maskSourceLayout_, nullptr);
    }
    if (gradientPipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, gradientPipelineLayout_, nullptr);
    }
    if (gradientSourceLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, gradientSourceLayout_, nullptr);
    }
    if (colorMatrixPipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, colorMatrixPipelineLayout_, nullptr);
    }
    if (colorMatrixSourceLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, colorMatrixSourceLayout_, nullptr);
    }
    if (shadowPipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, shadowPipelineLayout_, nullptr);
    }
    if (shadowSourceLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, shadowSourceLayout_, nullptr);
    }
    if (layout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, layout_, nullptr);
    }
    if (sourceLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, sourceLayout_, nullptr);
    }
    if (clipLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, clipLayout_, nullptr);
    }
}

bool CompositePipelines::ensureInitialized() {
    if (initialized_) {
        return layout_ != VK_NULL_HANDLE;
    }
    initialized_ = true;

    if (compositeVert_.create(std::span<const uint32_t>(kCompositeVertSpv)) != VK_SUCCESS ||
        compositeFrag_.create(std::span<const uint32_t>(kCompositeFragSpv)) != VK_SUCCESS ||
        shadowMeshVert_.create(std::span<const uint32_t>(kShadowMeshVertSpv)) != VK_SUCCESS ||
        shadowFrag_.create(std::span<const uint32_t>(kShadowCompositeFragSpv)) != VK_SUCCESS ||
        shadowMeshFrag_.create(std::span<const uint32_t>(kShadowMeshCompositeFragSpv)) != VK_SUCCESS ||
        colorMatrixFrag_.create(std::span<const uint32_t>(kCompositeColorMatrixFragSpv)) != VK_SUCCESS ||
        gradientFrag_.create(std::span<const uint32_t>(kCompositeGradientFragSpv)) != VK_SUCCESS ||
        maskFrag_.create(std::span<const uint32_t>(kCompositeMaskFragSpv)) != VK_SUCCESS ||
        sdfEffectFrags_[0].create(std::span<const uint32_t>(kCompositeSDFEffect0Spv)) != VK_SUCCESS ||
        sdfEffectFrags_[1].create(std::span<const uint32_t>(kCompositeSDFEffect1Spv)) != VK_SUCCESS ||
        sdfEffectFrags_[2].create(std::span<const uint32_t>(kCompositeSDFEffect2Spv)) != VK_SUCCESS ||
        sdfEffectFrags_[3].create(std::span<const uint32_t>(kCompositeSDFEffect3Spv)) != VK_SUCCESS) {
        return false;
    }

    VkDevice vkDevice = device_.device();

    const VkDescriptorSetLayoutBinding clipBinding{
        0,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        1,
        VK_SHADER_STAGE_FRAGMENT_BIT,
        nullptr
    };
    if (!createDescriptorSetLayout(vkDevice, std::span(&clipBinding, 1), clipLayout_)) {
        return false;
    }

    const VkDescriptorSetLayoutBinding sourceBinding{
        0,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        1,
        VK_SHADER_STAGE_FRAGMENT_BIT,
        nullptr
    };
    if (!createDescriptorSetLayout(vkDevice, std::span(&sourceBinding, 1), sourceLayout_) ||
        !createTwoSetPipelineLayout(vkDevice, clipLayout_, sourceLayout_, layout_)) {
        return false;
    }

    const VkDescriptorSetLayoutBinding shadowBindings[4] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    if (!createDescriptorSetLayout(vkDevice, shadowBindings, shadowSourceLayout_) ||
        !createTwoSetPipelineLayout(vkDevice, clipLayout_, shadowSourceLayout_, shadowPipelineLayout_)) {
        return false;
    }

    const VkDescriptorSetLayoutBinding colorMatrixBindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    if (!createDescriptorSetLayout(vkDevice, colorMatrixBindings, colorMatrixSourceLayout_) ||
        !createTwoSetPipelineLayout(vkDevice, clipLayout_, colorMatrixSourceLayout_, colorMatrixPipelineLayout_)) {
        return false;
    }

    const VkDescriptorSetLayoutBinding sharedTripleBindings[3] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    if (!createDescriptorSetLayout(vkDevice, sharedTripleBindings, gradientSourceLayout_) ||
        !createTwoSetPipelineLayout(vkDevice, clipLayout_, gradientSourceLayout_, gradientPipelineLayout_)) {
        return false;
    }
    if (!createDescriptorSetLayout(vkDevice, sharedTripleBindings, maskSourceLayout_) ||
        !createTwoSetPipelineLayout(vkDevice, clipLayout_, maskSourceLayout_, maskPipelineLayout_)) {
        return false;
    }

    const VkDescriptorSetLayoutBinding sdfEffectBindings[3] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    for (uint32_t kind = 0; kind < 4; ++kind) {
        if (!createDescriptorSetLayout(vkDevice, sdfEffectBindings, sdfEffectSourceLayouts_[kind]) ||
            !createTwoSetPipelineLayout(
                vkDevice,
                clipLayout_,
                sdfEffectSourceLayouts_[kind],
                sdfEffectPipelineLayouts_[kind]
            )) {
            return false;
        }
    }
    return true;
}

bool CompositePipelines::prepare(VkFormat format) {
    bool prepared = true;
    for (const CompositingMode mode : {CompositingMode::SourceOver, CompositingMode::DestinationOut}) {
        for (size_t variant = 0; variant < rendering::kCompositeVariantCount; ++variant) {
            for (const bool solid : {false, true}) {
                prepared = pipeline(format, mode, static_cast<CompositeVariant>(variant), solid, false, false) != VK_NULL_HANDLE &&
                    prepared;
            }
        }
    }
    for (const bool solid : {false, true}) {
        prepared = pipeline(format, CompositingMode::SourceOver, CompositeVariant::Plain, solid, true, false) != VK_NULL_HANDLE &&
            prepared;
    }
    // Prewarm mipmapped pipelines (wallpapers/photos) and common extended composite pipelines.
    for (size_t variant = 0; variant < rendering::kCompositeVariantCount; ++variant) {
        pipeline(format, CompositingMode::SourceOver, static_cast<CompositeVariant>(variant), false, false, true);
    }
    pipeline(format, CompositingMode::SourceOver, CompositeVariant::Plain, false, true, true);
    pipeline(format, CompositingMode::DestinationIn, CompositeVariant::Plain, false, false, false);
    pipeline(format, CompositingMode::Multiply, CompositeVariant::Plain, false, false, false);
    shadowPipeline(format, CompositingMode::SourceOver, false);
    shadowPipeline(format, CompositingMode::SourceOver, true);
    colorMatrixPipeline(format, CompositingMode::SourceOver, false);
    colorMatrixPipeline(format, CompositingMode::SourceOver, true);
    gradientPipeline(format, CompositingMode::SourceOver);
    gradientPipeline(format, CompositingMode::DestinationIn);
    maskedPipeline(format, CompositingMode::SourceOver, false);
    maskedPipeline(format, CompositingMode::SourceOver, true);
    for (uint32_t kind = 0; kind < 4; ++kind) {
        sdfEffectPipeline(format, CompositingMode::SourceOver, kind);
    }
    if (device_.capabilities().supportsRasterizationOrderColorAttachmentAccess) {
        std::vector<RenderPassMode> modes{RenderPassMode::programmableBlend};
        if (device_.capabilities().supportsIndependentBlend) {
            modes.push_back(RenderPassMode::cornerMaskAttachment);
        }
        for (const RenderPassMode passMode : modes) {
            for (const CompositingMode mode : {CompositingMode::SourceOver, CompositingMode::DestinationOut}) {
                for (size_t variant = 0; variant < rendering::kCompositeVariantCount; ++variant) {
                    for (const bool solid : {false, true}) {
                        pipeline(format, mode, static_cast<CompositeVariant>(variant), solid, false, false, passMode);
                    }
                }
            }
            for (const bool solid : {false, true}) {
                pipeline(format, CompositingMode::SourceOver, CompositeVariant::Plain, solid, true, false, passMode);
            }
            for (size_t variant = 0; variant < rendering::kCompositeVariantCount; ++variant) {
                pipeline(format, CompositingMode::SourceOver, static_cast<CompositeVariant>(variant), false, false, true, passMode);
            }
            pipeline(format, CompositingMode::SourceOver, CompositeVariant::Plain, false, true, true, passMode);
            pipeline(format, CompositingMode::DestinationIn, CompositeVariant::Plain, false, false, false, passMode);
            pipeline(format, CompositingMode::Multiply, CompositeVariant::Plain, false, false, false, passMode);
            shadowPipeline(format, CompositingMode::SourceOver, false, passMode);
            shadowPipeline(format, CompositingMode::SourceOver, true, passMode);
            colorMatrixPipeline(format, CompositingMode::SourceOver, false, passMode);
            colorMatrixPipeline(format, CompositingMode::SourceOver, true, passMode);
            gradientPipeline(format, CompositingMode::SourceOver, passMode);
            gradientPipeline(format, CompositingMode::DestinationIn, passMode);
            maskedPipeline(format, CompositingMode::SourceOver, false, passMode);
            maskedPipeline(format, CompositingMode::SourceOver, true, passMode);
            for (uint32_t kind = 0; kind < 4; ++kind) {
                sdfEffectPipeline(format, CompositingMode::SourceOver, kind, passMode);
            }
        }
    }
    return prepared;
}

VkPipeline CompositePipelines::pipeline(
    VkFormat format,
    CompositingMode mode,
    CompositeVariant variant,
    bool solid,
    bool opaque,
    bool mipmapped,
    RenderPassMode passMode
) {
    const bool usesMipmap = !solid && mipmapped;
    const uint64_t key = pipelineKey(format, mode, variant, solid, opaque, usesMipmap, passMode);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second;
    }
    if (!ensureInitialized() || format == VK_FORMAT_UNDEFINED ||
        !device_.capabilities().supportsFormat(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, !opaque)) {
        return VK_NULL_HANDLE;
    }
    VkRenderPass renderPass = encoder_.compatibleRenderPass(format, passMode);
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    struct SpecData {
        uint32_t variant = 0;
        VkBool32 solid = VK_FALSE;
        VkBool32 mipmapped = VK_FALSE;
    } specData{
        static_cast<uint32_t>(opaque ? CompositeVariant::Plain : variant),
        solid ? VK_TRUE : VK_FALSE,
        usesMipmap ? VK_TRUE : VK_FALSE,
    };

    const VkSpecializationMapEntry specEntries[3] = {
        {0, offsetof(SpecData, variant), sizeof(uint32_t)},
        {1, offsetof(SpecData, solid), sizeof(VkBool32)},
        {2, offsetof(SpecData, mipmapped), sizeof(VkBool32)},
    };
    VkSpecializationInfo specInfo{};
    specInfo.mapEntryCount = 3;
    specInfo.pMapEntries = specEntries;
    specInfo.dataSize = sizeof(SpecData);
    specInfo.pData = &specData;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = compositeVert_.handle();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = compositeFrag_.handle();
    stages[1].pName = "main";
    stages[1].pSpecializationInfo = &specInfo;

    VkVertexInputBindingDescription bindingDesc{};
    bindingDesc.binding = 0;
    bindingDesc.stride = sizeof(CompositeInstanceData);
    bindingDesc.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    VkVertexInputAttributeDescription attributes[11]{};
    fillInstanceAttributes(attributes, 0);

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &bindingDesc;
    vertexInput.vertexAttributeDescriptionCount = 11;
    vertexInput.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;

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

    VkPipelineColorBlendAttachmentState blendAttachments[2]{};
    VkPipelineColorBlendStateCreateInfo colorBlend{};
    fillColorBlendState(colorBlend, blendAttachments, compositeBlendAttachment(mode, opaque), passMode);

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
    pipelineInfo.layout = layout_;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    pipelines_.emplace(key, created);
    return created;
}

VkPipeline CompositePipelines::shadowPipeline(
    VkFormat format,
    CompositingMode mode,
    bool mesh,
    RenderPassMode passMode
) {
    const uint64_t key = (static_cast<uint64_t>(passMode) << 48) |
        (static_cast<uint64_t>(format) << 8) |
        (static_cast<uint64_t>(mode) << 1) |
        (mesh ? 1 : 0);
    const auto found = shadowPipelines_.find(key);
    if (found != shadowPipelines_.end()) {
        return found->second;
    }
    if (!ensureInitialized() || format == VK_FORMAT_UNDEFINED ||
        !device_.capabilities().supportsFormat(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, true)) {
        return VK_NULL_HANDLE;
    }
    VkRenderPass renderPass = encoder_.compatibleRenderPass(format, passMode);
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = mesh ? shadowMeshVert_.handle() : compositeVert_.handle();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = mesh ? shadowMeshFrag_.handle() : shadowFrag_.handle();
    stages[1].pName = "main";

    VkVertexInputBindingDescription bindings[2]{};
    VkVertexInputAttributeDescription allAttributes[14]{};
    VkVertexInputAttributeDescription instanceAttrs[11]{};
    fillInstanceAttributes(instanceAttrs, mesh ? 1u : 0u);

    uint32_t bindingCount = 1;
    uint32_t attributeCount = 11;
    if (mesh) {
        bindingCount = 2;
        attributeCount = 0;
        bindings[0].binding = 0;
        bindings[0].stride = sizeof(rendering::ShadowVertex);
        bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        bindings[1].binding = 1;
        bindings[1].stride = sizeof(CompositeInstanceData);
        bindings[1].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
        for (const uint32_t location : {4u, 5u, 7u, 8u, 9u, 10u}) {
            allAttributes[attributeCount++] = instanceAttrs[location];
        }
        for (uint32_t index = 0; index < 3; ++index) {
            allAttributes[attributeCount].location = 11 + index;
            allAttributes[attributeCount].binding = 0;
            allAttributes[attributeCount].format = VK_FORMAT_R32G32_SFLOAT;
            allAttributes[attributeCount].offset = index * 8;
            ++attributeCount;
        }
    } else {
        bindings[0].binding = 0;
        bindings[0].stride = sizeof(CompositeInstanceData);
        bindings[0].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
        for (uint32_t index = 0; index < 11; ++index) {
            allAttributes[index] = instanceAttrs[index];
        }
    }

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = bindingCount;
    vertexInput.pVertexBindingDescriptions = bindings;
    vertexInput.vertexAttributeDescriptionCount = attributeCount;
    vertexInput.pVertexAttributeDescriptions = allAttributes;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = mesh ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;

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

    VkPipelineColorBlendAttachmentState blendAttachments[2]{};
    VkPipelineColorBlendStateCreateInfo colorBlend{};
    fillColorBlendState(colorBlend, blendAttachments, compositeBlendAttachment(mode, false), passMode);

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
    pipelineInfo.layout = shadowPipelineLayout_;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    shadowPipelines_.emplace(key, created);
    return created;
}

VkPipeline CompositePipelines::createExtendedPipeline(
    VkFormat format,
    CompositingMode mode,
    VkShaderModule fragmentModule,
    VkPipelineLayout pipelineLayout,
    const VkSpecializationInfo *fragmentSpecialization,
    RenderPassMode passMode
) {
    if (!ensureInitialized() || format == VK_FORMAT_UNDEFINED ||
        !device_.capabilities().supportsFormat(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, true)) {
        return VK_NULL_HANDLE;
    }
    VkRenderPass renderPass = encoder_.compatibleRenderPass(format, passMode);
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = compositeVert_.handle();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragmentModule;
    stages[1].pName = "main";
    stages[1].pSpecializationInfo = fragmentSpecialization;

    VkVertexInputBindingDescription bindingDesc{};
    bindingDesc.binding = 0;
    bindingDesc.stride = sizeof(CompositeInstanceData);
    bindingDesc.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    VkVertexInputAttributeDescription attributes[11]{};
    fillInstanceAttributes(attributes, 0);

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &bindingDesc;
    vertexInput.vertexAttributeDescriptionCount = 11;
    vertexInput.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;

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

    VkPipelineColorBlendAttachmentState blendAttachments[2]{};
    VkPipelineColorBlendStateCreateInfo colorBlend{};
    fillColorBlendState(colorBlend, blendAttachments, compositeBlendAttachment(mode, false), passMode);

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
    pipelineInfo.layout = pipelineLayout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return created;
}

VkPipeline CompositePipelines::colorMatrixPipeline(
    VkFormat format,
    CompositingMode mode,
    bool mipmapped,
    RenderPassMode passMode
) {
    const uint64_t key = (static_cast<uint64_t>(passMode) << 48) |
        (static_cast<uint64_t>(format) << 9) |
        (static_cast<uint64_t>(mode) << 1) |
        (mipmapped ? 1ull : 0ull);
    const auto found = colorMatrixPipelines_.find(key);
    if (found != colorMatrixPipelines_.end()) {
        return found->second;
    }
    const VkBool32 mipFlag = mipmapped ? VK_TRUE : VK_FALSE;
    const VkSpecializationMapEntry specEntry{0, 0, sizeof(VkBool32)};
    VkSpecializationInfo specInfo{};
    specInfo.mapEntryCount = 1;
    specInfo.pMapEntries = &specEntry;
    specInfo.dataSize = sizeof(VkBool32);
    specInfo.pData = &mipFlag;
    VkPipeline created = createExtendedPipeline(
        format,
        mode,
        colorMatrixFrag_.handle(),
        colorMatrixPipelineLayout_,
        &specInfo,
        passMode
    );
    if (created == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    colorMatrixPipelines_.emplace(key, created);
    return created;
}

VkPipeline CompositePipelines::gradientPipeline(
    VkFormat format,
    CompositingMode mode,
    RenderPassMode passMode
) {
    const uint64_t key = (static_cast<uint64_t>(passMode) << 48) |
        (static_cast<uint64_t>(format) << 8) |
        static_cast<uint64_t>(mode);
    const auto found = gradientPipelines_.find(key);
    if (found != gradientPipelines_.end()) {
        return found->second;
    }
    VkPipeline created = createExtendedPipeline(
        format,
        mode,
        gradientFrag_.handle(),
        gradientPipelineLayout_,
        nullptr,
        passMode
    );
    if (created == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    gradientPipelines_.emplace(key, created);
    return created;
}

VkPipeline CompositePipelines::maskedPipeline(
    VkFormat format,
    CompositingMode mode,
    bool mipmapped,
    RenderPassMode passMode
) {
    const uint64_t key = (static_cast<uint64_t>(passMode) << 48) |
        (static_cast<uint64_t>(format) << 9) |
        (static_cast<uint64_t>(mode) << 1) |
        (mipmapped ? 1ull : 0ull);
    const auto found = maskPipelines_.find(key);
    if (found != maskPipelines_.end()) {
        return found->second;
    }
    const VkBool32 mipFlag = mipmapped ? VK_TRUE : VK_FALSE;
    const VkSpecializationMapEntry specEntry{0, 0, sizeof(VkBool32)};
    VkSpecializationInfo specInfo{};
    specInfo.mapEntryCount = 1;
    specInfo.pMapEntries = &specEntry;
    specInfo.dataSize = sizeof(VkBool32);
    specInfo.pData = &mipFlag;
    VkPipeline created = createExtendedPipeline(
        format,
        mode,
        maskFrag_.handle(),
        maskPipelineLayout_,
        &specInfo,
        passMode
    );
    if (created == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    maskPipelines_.emplace(key, created);
    return created;
}

VkPipeline CompositePipelines::sdfEffectPipeline(
    VkFormat format,
    CompositingMode mode,
    uint32_t kind,
    RenderPassMode passMode
) {
    const uint64_t key = (static_cast<uint64_t>(passMode) << 48) |
        (static_cast<uint64_t>(format) << 16) |
        (static_cast<uint64_t>(mode) << 8) |
        kind;
    const auto found = sdfEffectPipelines_.find(key);
    if (found != sdfEffectPipelines_.end()) {
        return found->second;
    }
    if (!ensureInitialized() || kind >= 4 || format == VK_FORMAT_UNDEFINED ||
        !device_.capabilities().supportsFormat(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, true)) {
        return VK_NULL_HANDLE;
    }
    VkRenderPass renderPass = encoder_.compatibleRenderPass(format, passMode);
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = compositeVert_.handle();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = sdfEffectFrags_[kind].handle();
    stages[1].pName = "main";

    VkVertexInputBindingDescription bindingDesc{};
    bindingDesc.binding = 0;
    bindingDesc.stride = sizeof(CompositeInstanceData);
    bindingDesc.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    VkVertexInputAttributeDescription attributes[11]{};
    fillInstanceAttributes(attributes, 0);

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &bindingDesc;
    vertexInput.vertexAttributeDescriptionCount = 11;
    vertexInput.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;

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

    VkPipelineColorBlendAttachmentState blendAttachments[2]{};
    VkPipelineColorBlendStateCreateInfo colorBlend{};
    fillColorBlendState(colorBlend, blendAttachments, compositeBlendAttachment(mode, false), passMode);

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
    pipelineInfo.layout = sdfEffectPipelineLayouts_[kind];
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    sdfEffectPipelines_.emplace(key, created);
    return created;
}

VkSampler CompositePipelines::gaussianSampler(VkFormat sourceFormat) {
    if (!device_.capabilities().supportsLinearFiltering(sourceFormat)) {
        return device_.sampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, false);
    }
    if (gaussianSampler_ == VK_NULL_HANDLE) {
        VkSamplerCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        info.magFilter = VK_FILTER_LINEAR;
        info.minFilter = VK_FILTER_LINEAR;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.minLod = 0.0f;
        info.maxLod = 32.0f;
        if (device_.capabilities().supportsSamplerAnisotropy && device_.capabilities().maxSamplerAnisotropy > 1.0f) {
            info.anisotropyEnable = VK_TRUE;
            info.maxAnisotropy = std::min(8.0f, device_.capabilities().maxSamplerAnisotropy);
        }
        vkCreateSampler(device_.device(), &info, nullptr, &gaussianSampler_);
    }
    return gaussianSampler_;
}

VkSampler CompositePipelines::sampler(
    ContentFilter minification,
    ContentFilter magnification,
    bool mipmapped,
    VkFormat sourceFormat
) const {
    if (!device_.capabilities().supportsLinearFiltering(sourceFormat)) {
        return device_.sampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, true);
    }
    const bool trilinear = mipmapped && minification == ContentFilter::Trilinear;
    const VkFilter minFilter = minification == ContentFilter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    const VkFilter magFilter = magnification == ContentFilter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    const VkSamplerMipmapMode mipMode = trilinear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    return device_.sampler(minFilter, magFilter, mipMode, !trilinear);
}

VkSampler CompositePipelines::repeatingSampler(VkFormat sourceFormat) {
    if (!device_.capabilities().supportsLinearFiltering(sourceFormat)) {
        return device_.sampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, true);
    }
    if (repeatingSampler_ == VK_NULL_HANDLE) {
        VkSamplerCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        info.magFilter = VK_FILTER_LINEAR;
        info.minFilter = VK_FILTER_LINEAR;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        info.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        info.minLod = 0.0f;
        info.maxLod = 0.0f;
        vkCreateSampler(device_.device(), &info, nullptr, &repeatingSampler_);
    }
    return repeatingSampler_;
}

VkSampler CompositePipelines::nearestSampler() const {
    return device_.sampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, true);
}

VkImageView CompositePipelines::gradientNoiseView() {
    if (!gradientNoise_) {
        using rendering::kGradientNoiseWidth;
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
        bool swapsBGRA = false;
        if (!device_.capabilities().supportsFormat(format, usage)) {
            format = VK_FORMAT_R8G8B8A8_UNORM;
            swapsBGRA = true;
            if (!device_.capabilities().supportsFormat(format, usage)) {
                return VK_NULL_HANDLE;
            }
        }
        Image::Descriptor descriptor{};
        descriptor.width = kGradientNoiseWidth;
        descriptor.height = kGradientNoiseWidth;
        descriptor.format = format;
        descriptor.usage = usage;
        descriptor.mipLevelCount = 1;
        auto created = Image::create(device_, descriptor);
        if (!created) {
            return VK_NULL_HANDLE;
        }
        const auto &noise = rendering::gradientNoiseTexels();
        MappedBuffer staging(device_.device());
        if (staging.create(device_.physicalDevice(), noise.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT) != VK_SUCCESS ||
            !staging.contents()) {
            return VK_NULL_HANDLE;
        }
        auto *dst = static_cast<uint8_t *>(staging.contents());
        std::memcpy(dst, noise.data(), noise.size());
        if (swapsBGRA) {
            for (size_t index = 0; index < noise.size(); index += 4) {
                std::swap(dst[index], dst[index + 2]);
            }
        }
        const VkBuffer stagingHandle = staging.handle();
        Image *img = created.get();
        const bool uploaded = device_.submitImmediate([img, stagingHandle](VkCommandBuffer cmd) {
            FrameEncoder::transitionImageLevels(
                cmd,
                *img,
                0,
                1,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                false
            );
            VkBufferImageCopy region{};
            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.mipLevel = 0;
            region.imageSubresource.baseArrayLayer = 0;
            region.imageSubresource.layerCount = 1;
            region.imageExtent = {kGradientNoiseWidth, kGradientNoiseWidth, 1};
            vkCmdCopyBufferToImage(cmd, stagingHandle, img->image(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            FrameEncoder::transitionImageLevels(
                cmd,
                *img,
                0,
                1,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT,
                true
            );
        });
        if (!uploaded) {
            return VK_NULL_HANDLE;
        }
        gradientNoise_ = std::move(created);
    }
    return gradientNoise_ ? gradientNoise_->view() : VK_NULL_HANDLE;
}

VkImageView CompositePipelines::transparentView() {
    if (!transparent_) {
        Image::Descriptor descriptor{};
        descriptor.width = 1;
        descriptor.height = 1;
        descriptor.format = VK_FORMAT_R8G8B8A8_UNORM;
        descriptor.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        descriptor.mipLevelCount = 1;
        transparent_ = Image::create(device_, descriptor);
        if (transparent_) {
            Image *img = transparent_.get();
            device_.submitImmediate([img](VkCommandBuffer cmd) {
                FrameEncoder::transitionImageLevels(
                    cmd,
                    *img,
                    0,
                    1,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_TRANSFER_WRITE_BIT,
                    false
                );
                VkClearColorValue zero{};
                VkImageSubresourceRange range{};
                range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                range.baseMipLevel = 0;
                range.levelCount = 1;
                range.baseArrayLayer = 0;
                range.layerCount = 1;
                vkCmdClearColorImage(cmd, img->image(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
                FrameEncoder::transitionImageLevels(
                    cmd,
                    *img,
                    0,
                    1,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_SHADER_READ_BIT,
                    true
                );
            });
        }
    }
    return transparent_ ? transparent_->view() : VK_NULL_HANDLE;
}

PreparedCompositeRun prepareCompositeRun(
    const rendering::CompositeRun &run,
    std::span<const rendering::CompositeBatch> batches,
    VkFormat format,
    CompositePipelines &pipelines,
    DescriptorArena &descriptors,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment
) {
    PreparedCompositeRun prepared;
    const double renderScale = run.renderScale;
    const Point translation = run.translation;
    const double originX = run.surfaceOriginX;
    const double originY = run.surfaceOriginY;

    enum class BatchKind : uint8_t {
        plain,
        shadow,
        colorMatrix,
        gradient,
        mask,
        sdfEffect,
    };

    struct BatchDraw {
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
        VkDescriptorSet source = VK_NULL_HANDLE;
        BatchKind kind = BatchKind::plain;
        CompositingMode compositingMode = CompositingMode::SourceOver;
        CompositeVariant variant = CompositeVariant::Plain;
        bool solid = false;
        bool opaque = false;
        bool mipmapped = false;
        uint32_t sdfKind = 0;
        uint32_t firstInstance = 0;
        uint32_t instanceCount = 0;
        bool mesh = false;
        BufferAllocation meshVertices;
        BufferAllocation meshIndices;
        uint32_t indexCount = 0;
        std::array<double, 4> meshScissor{};
    };

    struct RunDraw {
        CompositePipelines *pipelines = nullptr;
        BufferAllocation instances;
        VkDescriptorSet clips = VK_NULL_HANDLE;
        VkPipelineLayout clipPipelineLayout = VK_NULL_HANDLE;
        std::vector<BatchDraw> batches;
        std::vector<const void *> auditReads;
        uint32_t scissorWidth = 0;
        uint32_t scissorHeight = 0;
    };

    if (run.scissorWidth == 0 || run.scissorHeight == 0) {
        prepared.draw = [](VkCommandBuffer, const DrawTarget &, AuditRecord *) {};
        return prepared;
    }

    auto draw = std::make_shared<RunDraw>();
    draw->pipelines = &pipelines;
    draw->scissorWidth = run.scissorWidth;
    draw->scissorHeight = run.scissorHeight;

    const bool groupSurface = originX != 0 || originY != 0 ||
        run.targetPixelSize.width != static_cast<double>(run.scissorWidth) ||
        run.targetPixelSize.height != static_cast<double>(run.scissorHeight);
    const Size clipTargetSize = groupSurface
        ? Size{static_cast<double>(run.scissorWidth), static_cast<double>(run.scissorHeight)}
        : run.targetPixelSize;

    std::vector<CompositeInstanceData> instances;
    std::vector<RoundedClipData> clips;

    for (const rendering::CompositeBatch &batch : batches) {
        const rendering::CompositeBatchKey &key = batch.key;
        const rendering::ShadowDraw *shadow = key.shadowDraw.get();
        const bool mesh = shadow && shadow->drawsMesh();
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;

        BatchKind batchKind = BatchKind::plain;
        const rendering::SDFEffectDraw *effect = key.sdfEffectDraw.get();
        std::vector<BatchDraw> effectDraws;
        if (effect) {
            batchKind = BatchKind::sdfEffect;
            if (!effect->encoded && effect->draws) {
                effect->encoded = std::make_shared<std::vector<SDFEffectOperationData>>(
                    sdfEffectOperations(*effect->draws)
                );
            }
            const auto *operations = static_cast<const std::vector<SDFEffectOperationData> *>(effect->encoded.get());
            for (size_t index = 0; operations && index < operations->size(); ++index) {
                const uint32_t kind = (*operations)[index].kind;
                BatchDraw operationDraw;
                operationDraw.pipeline = pipelines.sdfEffectPipeline(format, key.compositingMode, kind);
                operationDraw.pipelineLayout = pipelines.sdfEffectPipelineLayout(kind);
                operationDraw.kind = BatchKind::sdfEffect;
                operationDraw.compositingMode = key.compositingMode;
                operationDraw.sdfKind = kind;
                if (operationDraw.pipeline == VK_NULL_HANDLE || operationDraw.pipelineLayout == VK_NULL_HANDLE) {
                    effectDraws.clear();
                    break;
                }
                effectDraws.push_back(std::move(operationDraw));
            }
            if (!effectDraws.empty()) {
                pipeline = effectDraws.front().pipeline;
                pipelineLayout = effectDraws.front().pipelineLayout;
            }
        } else if (shadow) {
            batchKind = BatchKind::shadow;
            pipeline = pipelines.shadowPipeline(format, key.compositingMode, mesh);
            pipelineLayout = pipelines.shadowPipelineLayout();
        } else if (key.colorMatrixDraw) {
            batchKind = BatchKind::colorMatrix;
            pipeline = pipelines.colorMatrixPipeline(format, key.compositingMode, key.mipmapped);
            pipelineLayout = pipelines.colorMatrixPipelineLayout();
        } else if (key.gradientDraw) {
            batchKind = BatchKind::gradient;
            pipeline = pipelines.gradientPipeline(format, key.compositingMode);
            pipelineLayout = pipelines.gradientPipelineLayout();
        } else if (key.maskDraw) {
            batchKind = BatchKind::mask;
            pipeline = pipelines.maskedPipeline(format, key.compositingMode, key.mipmapped);
            pipelineLayout = pipelines.maskPipelineLayout();
        } else {
            batchKind = BatchKind::plain;
            pipeline = pipelines.pipeline(format, key.compositingMode, key.variant, key.solid, key.opaque, key.mipmapped);
            pipelineLayout = pipelines.pipelineLayout();
        }

        VkImageView view = VK_NULL_HANDLE;
        VkFormat sampledFormat = VK_FORMAT_R8G8B8A8_UNORM;
        if (key.solid || !key.texture) {
            view = pipelines.transparentView();
        } else if (Image *sampledImage = vulkan::image(batch.items.front().content->surface)) {
            view = sampledImage->view();
            sampledFormat = sampledImage->format();
            prepared.reads.push_back(batch.items.front().content->surface);
            draw->auditReads.push_back(sampledImage->root());
        }
        if (pipeline == VK_NULL_HANDLE || pipelineLayout == VK_NULL_HANDLE || view == VK_NULL_HANDLE) {
            ++prepared.unsupportedBatches;
            continue;
        }

        BatchDraw batchDraw;
        batchDraw.pipeline = pipeline;
        batchDraw.pipelineLayout = pipelineLayout;
        batchDraw.kind = batchKind;
        batchDraw.compositingMode = key.compositingMode;
        batchDraw.variant = key.variant;
        batchDraw.solid = key.solid;
        batchDraw.opaque = key.opaque;
        batchDraw.mipmapped = key.mipmapped;
        batchDraw.firstInstance = static_cast<uint32_t>(instances.size());
        const VkSampler sampler = pipelines.sampler(
            key.minificationFilter,
            key.magnificationFilter,
            key.mipmapped,
            sampledFormat
        );

        if (effect) {
            const auto &operations = *static_cast<const std::vector<SDFEffectOperationData> *>(effect->encoded.get());
            const auto &content = *batch.items.front().content;
            const Size inputSize = content.sdfEffect ? content.sdfEffect->inputPixelSize : Size{};
            const SDFInputSizeData inputPixelSize{
                {static_cast<float>(inputSize.width), static_cast<float>(inputSize.height)},
                {}
            };
            const BufferAllocation sizeData = uploads.allocate(
                &inputPixelSize,
                sizeof(inputPixelSize),
                storageOffsetAlignment
            );
            bool encoded = static_cast<bool>(sizeData);
            const VkSampler nearestSampler = pipelines.sampler(
                ContentFilter::Nearest,
                ContentFilter::Nearest,
                false,
                sampledFormat
            );
            for (size_t index = 0; encoded && index < effectDraws.size(); ++index) {
                const SDFEffectOperationData &operation = operations[index];
                const BufferAllocation uniformData = uploads.allocate(
                    alignUp(operation.uniforms.size(), 16),
                    storageOffsetAlignment
                );
                if (!uniformData) {
                    encoded = false;
                    break;
                }
                std::memset(uniformData.mapped, 0, uniformData.size);
                std::memcpy(uniformData.mapped, operation.uniforms.data(), operation.uniforms.size());
                effectDraws[index].source = descriptors.allocate(
                    pipelines.sdfEffectLayout(operation.kind),
                    {
                        DescriptorBinding::combinedImageSampler(0, view, nearestSampler),
                        DescriptorBinding::storageBuffer(1, uniformData),
                        DescriptorBinding::storageBuffer(2, sizeData),
                    }
                );
                if (effectDraws[index].source == VK_NULL_HANDLE) {
                    encoded = false;
                    break;
                }
            }
            if (!encoded) {
                ++prepared.unsupportedBatches;
                continue;
            }
        } else if (const auto &matrix = key.colorMatrixDraw) {
            struct ColorMatrixDrawParameters {
                std::array<std::array<float, 4>, 5> columns;
                uint32_t operation;
                std::array<uint32_t, 3> padding;
            };
            static_assert(sizeof(ColorMatrixDrawParameters) == 96, "std430 layout of ColorMatrixDrawParameters");
            const ColorMatrixDrawParameters parameters{
                matrix->columns,
                static_cast<uint32_t>(matrix->operation),
                {}
            };
            const BufferAllocation parameterData = uploads.allocate(
                &parameters,
                sizeof(parameters),
                storageOffsetAlignment
            );
            if (!parameterData) {
                ++prepared.unsupportedBatches;
                continue;
            }
            batchDraw.source = descriptors.allocate(
                pipelines.colorMatrixLayout(),
                {
                    DescriptorBinding::combinedImageSampler(0, view, sampler),
                    DescriptorBinding::storageBuffer(1, parameterData),
                }
            );
            if (batchDraw.source == VK_NULL_HANDLE) {
                ++prepared.unsupportedBatches;
                continue;
            }
        } else if (const auto &gradient = key.gradientDraw) {
            struct GradientDrawParameters {
                std::array<float, 4> coordinates;
                uint32_t function;
                float noiseScale;
                std::array<uint32_t, 2> padding;
            };
            static_assert(sizeof(GradientDrawParameters) == 32, "std430 layout of GradientDrawParameters");
            const float step = rendering::gradientNoiseStep(corePixelFormat(format));
            const VkImageView noise = pipelines.gradientNoiseView();
            const float noiseScale = (noise != VK_NULL_HANDLE)
                ? (gradient->noiseAmplitude * step)
                : 0.0f;
            const GradientDrawParameters parameters{
                gradient->coordinates,
                static_cast<uint32_t>(gradient->function),
                noiseScale,
                {}
            };
            const BufferAllocation parameterData = uploads.allocate(
                &parameters,
                sizeof(parameters),
                storageOffsetAlignment
            );
            if (!parameterData) {
                ++prepared.unsupportedBatches;
                continue;
            }
            const VkSampler gradientSampler =
                gradient->function == rendering::GradientCoordinateFunction::conic
                ? pipelines.repeatingSampler(sampledFormat)
                : pipelines.sampler(ContentFilter::Linear, ContentFilter::Linear, false, sampledFormat);
            const VkImageView noiseView = noise != VK_NULL_HANDLE ? noise : pipelines.transparentView();
            batchDraw.source = descriptors.allocate(
                pipelines.gradientLayout(),
                {
                    DescriptorBinding::combinedImageSampler(0, view, gradientSampler),
                    DescriptorBinding::combinedImageSampler(1, noiseView, pipelines.nearestSampler()),
                    DescriptorBinding::storageBuffer(2, parameterData),
                }
            );
            if (batchDraw.source == VK_NULL_HANDLE) {
                ++prepared.unsupportedBatches;
                continue;
            }
        } else if (const auto &mask = key.maskDraw) {
            struct LayerMaskParameters {
                std::array<float, 4> transform;
                std::array<float, 4> sampleRect;
                uint32_t inverts;
                std::array<uint32_t, 3> padding;
            };
            static_assert(sizeof(LayerMaskParameters) == 48, "std430 layout of LayerMaskParameters");
            Image *maskImage = vulkan::image(mask->surface);
            if (!maskImage) {
                ++prepared.unsupportedBatches;
                continue;
            }
            const Rect &rect = mask->sampleRect;
            const LayerMaskParameters parameters{
                floats(mask->transform[0], mask->transform[1], mask->transform[2], mask->transform[3]),
                floats(rect.origin.x, rect.origin.y, rect.origin.x + rect.size.width, rect.origin.y + rect.size.height),
                mask->inverts ? 1u : 0u,
                {},
            };
            const BufferAllocation parameterData = uploads.allocate(
                &parameters,
                sizeof(parameters),
                storageOffsetAlignment
            );
            if (!parameterData) {
                ++prepared.unsupportedBatches;
                continue;
            }
            prepared.reads.push_back(mask->surface);
            draw->auditReads.push_back(maskImage->root());
            const VkSampler maskSampler = pipelines.sampler(
                ContentFilter::Linear,
                ContentFilter::Linear,
                false,
                maskImage->format()
            );
            batchDraw.source = descriptors.allocate(
                pipelines.maskLayout(),
                {
                    DescriptorBinding::combinedImageSampler(0, view, sampler),
                    DescriptorBinding::combinedImageSampler(1, maskImage->view(), maskSampler),
                    DescriptorBinding::storageBuffer(2, parameterData),
                }
            );
            if (batchDraw.source == VK_NULL_HANDLE) {
                ++prepared.unsupportedBatches;
                continue;
            }
        } else if (!shadow) {
            batchDraw.source = descriptors.allocate(
                pipelines.sourceLayout(),
                {DescriptorBinding::combinedImageSampler(0, view, sampler)}
            );
            if (batchDraw.source == VK_NULL_HANDLE) {
                ++prepared.unsupportedBatches;
                continue;
            }
        } else {
            ShadowParameters parameters{};
            parameters.color = shadow->color;
            parameters.coefficients = shadow->coefficients;
            parameters.sourceRect = shadow->sourceRect;
            parameters.kind = static_cast<uint32_t>(shadow->kind);
            parameters.inverted = shadow->inverted ? 1u : 0u;
            parameters.punchout = shadow->punchout ? 1u : 0u;
            parameters.sourceKind = static_cast<uint32_t>(shadow->sourceKind);
            parameters.sourceParameters = shadow->sourceParameters;
            if (mesh) {
                const rendering::RenderContent &entry = *batch.items.front().content;
                const Rect &frame = entry.frame;
                const Rect &atlas = entry.atlasRect;
                const Rect &original = shadow->meshFrame;
                const Size target = clipTargetSize;
                const double sx = frame.size.width / atlas.size.width / original.size.width;
                const double sy = frame.size.height / atlas.size.height / original.size.height;
                const double tx =
                    frame.origin.x - atlas.origin.x * original.size.width * sx - original.origin.x * sx + translation.x;
                const double ty =
                    frame.origin.y - atlas.origin.y * original.size.height * sy - original.origin.y * sy + translation.y;
                const double offsetX = groupSurface ? tx * renderScale - originX : tx * renderScale;
                const double offsetY = groupSurface ? ty * renderScale - originY : ty * renderScale;
                parameters.meshTransform = floats(
                    2.0 * sx * renderScale / target.width,
                    -2.0 * sy * renderScale / target.height,
                    2.0 * offsetX / target.width - 1.0,
                    1.0 - 2.0 * offsetY / target.height
                );
                const double left = std::max(0.0, std::floor((frame.origin.x + translation.x) * renderScale - originX));
                const double top = std::max(0.0, std::floor((frame.origin.y + translation.y) * renderScale - originY));
                const double right = std::min<double>(
                    run.scissorWidth,
                    std::ceil((frame.origin.x + frame.size.width + translation.x) * renderScale - originX)
                );
                const double bottom = std::min<double>(
                    run.scissorHeight,
                    std::ceil((frame.origin.y + frame.size.height + translation.y) * renderScale - originY)
                );
                batchDraw.mesh = true;
                batchDraw.meshScissor = {left, top, std::max(0.0, right - left), std::max(0.0, bottom - top)};
                batchDraw.indexCount = static_cast<uint32_t>(shadow->indices.size());
                batchDraw.meshVertices = uploads.allocate(
                    shadow->vertices.data(),
                    shadow->vertices.size() * sizeof(rendering::ShadowVertex),
                    4
                );
                const size_t indexBytes = (shadow->indices.size() * sizeof(uint16_t) + 3) & ~size_t{3};
                batchDraw.meshIndices = uploads.allocate(indexBytes, 4);
                if (!batchDraw.meshVertices || !batchDraw.meshIndices) {
                    ++prepared.unsupportedBatches;
                    continue;
                }
                std::memset(batchDraw.meshIndices.mapped, 0, indexBytes);
                std::memcpy(
                    batchDraw.meshIndices.mapped,
                    shadow->indices.data(),
                    shadow->indices.size() * sizeof(uint16_t)
                );
            }
            const BufferAllocation parameterData = uploads.allocate(
                &parameters,
                sizeof(parameters),
                storageOffsetAlignment
            );
            if (!parameterData) {
                ++prepared.unsupportedBatches;
                continue;
            }
            VkImageView sourceView = pipelines.transparentView();
            VkFormat shadowSourceFormat = VK_FORMAT_R8G8B8A8_UNORM;
            if (Image *sourceImg = vulkan::image(shadow->source)) {
                sourceView = sourceImg->view();
                shadowSourceFormat = sourceImg->format();
                prepared.reads.push_back(shadow->source);
                draw->auditReads.push_back(sourceImg->root());
            }
            const VkSampler sourceSampler = pipelines.sampler(
                key.minificationFilter,
                key.magnificationFilter,
                key.mipmapped,
                shadowSourceFormat
            );
            batchDraw.source = descriptors.allocate(
                pipelines.shadowLayout(),
                {
                    DescriptorBinding::combinedImageSampler(0, view, sampler),
                    DescriptorBinding::combinedImageSampler(1, view, pipelines.gaussianSampler(sampledFormat)),
                    DescriptorBinding::combinedImageSampler(2, sourceView, sourceSampler),
                    DescriptorBinding::storageBuffer(3, parameterData),
                }
            );
            if (batchDraw.source == VK_NULL_HANDLE) {
                ++prepared.unsupportedBatches;
                continue;
            }
        }

        for (const rendering::CompositeDrawItem &item : batch.items) {
            const rendering::RenderContent &content = *item.content;
            const Rect frame(
                content.frame.origin.x + translation.x,
                content.frame.origin.y + translation.y,
                content.frame.size.width,
                content.frame.size.height
            );
            CompositeInstanceData data{};
            if (const auto &color = content.solidColor) {
                data.atlasRect = floats((*color)[0], (*color)[1], (*color)[2], (*color)[3]);
            } else if (content.shadowDraw) {
                const Rect &atlas = content.atlasRect;
                data.atlasRect = floats(
                    atlas.origin.x,
                    atlas.origin.y,
                    atlas.origin.x + atlas.size.width,
                    atlas.origin.y + atlas.size.height
                );
                data.sampleRect = floats(0, 0, 1, 1);
            } else {
                const Rect &atlas = content.atlasRect;
                const Rect &sample = content.sampleRect;
                data.atlasRect = floats(
                    atlas.origin.x,
                    atlas.origin.y,
                    atlas.origin.x + atlas.size.width,
                    atlas.origin.y + atlas.size.height
                );
                data.sampleRect = floats(
                    sample.origin.x,
                    sample.origin.y,
                    sample.origin.x + sample.size.width,
                    sample.origin.y + sample.size.height
                );
            }
            if (groupSurface) {
                const double left = frame.origin.x * renderScale - originX;
                const double right = (frame.origin.x + frame.size.width) * renderScale - originX;
                const double top = frame.origin.y * renderScale - originY;
                const double bottom = (frame.origin.y + frame.size.height) * renderScale - originY;
                data.positionRect = floats(
                    left / clipTargetSize.width * 2.0 - 1.0,
                    1.0 - top / clipTargetSize.height * 2.0,
                    right / clipTargetSize.width * 2.0 - 1.0,
                    1.0 - bottom / clipTargetSize.height * 2.0
                );
            } else {
                const rendering::ClipSpaceRect clip = rendering::clipSpaceRect(frame, renderScale, run.targetPixelSize);
                data.positionRect = floats(clip.left, clip.top, clip.right, clip.bottom);
            }
            const auto &piece = item.instance.piece;
            data.pieceRect = floats(piece[0], piece[1], piece[2], piece[3]);
            const double pixelMinX = frame.origin.x * renderScale;
            const double pixelMinY = frame.origin.y * renderScale;
            const double pixelWidth = frame.size.width * renderScale;
            const double pixelHeight = frame.size.height * renderScale;
            data.pixelMap = {
                static_cast<float>(pixelMinX) - static_cast<float>(originX),
                static_cast<float>(pixelMinY) - static_cast<float>(originY),
                pixelWidth != 0.0 ? static_cast<float>(1.0 / pixelWidth) : 0.0f,
                pixelHeight != 0.0 ? static_cast<float>(1.0 / pixelHeight) : 0.0f,
            };
            data.edgeCoverage = {
                content.edgeCoverage[0],
                content.edgeCoverage[1],
                content.edgeCoverage[2],
                content.edgeCoverage[3]
            };
            data.localSize = {
                static_cast<float>(content.frame.size.width),
                static_cast<float>(content.frame.size.height)
            };
            data.opacity = static_cast<float>(content.opacity);
            data.tint = {content.tint[0], content.tint[1], content.tint[2], 1.0f};
            data.clipOffset = static_cast<uint32_t>(clips.size());
            for (size_t index = 0; index < content.roundedClips.size(); ++index) {
                if (index < rendering::kMaxOmittableClips && !(item.instance.clips & (uint32_t{1} << index))) {
                    continue;
                }
                clips.push_back(roundedClipData(content.roundedClips[index]));
            }
            data.clipCount = static_cast<uint32_t>(clips.size()) - data.clipOffset;
            instances.push_back(data);
        }
        batchDraw.instanceCount = static_cast<uint32_t>(instances.size()) - batchDraw.firstInstance;
        if (effect) {
            for (BatchDraw &operationDraw : effectDraws) {
                operationDraw.firstInstance = batchDraw.firstInstance;
                operationDraw.instanceCount = batchDraw.instanceCount;
                draw->batches.push_back(std::move(operationDraw));
            }
        } else {
            draw->batches.push_back(std::move(batchDraw));
        }
    }

    if (!instances.empty()) {
        draw->instances = uploads.allocate(
            instances.data(),
            instances.size() * sizeof(CompositeInstanceData),
            4
        );
        if (clips.empty()) {
            clips.emplace_back();
        }
        const size_t clipBytes = clips.size() * sizeof(RoundedClipData);
        const BufferAllocation clipData = uploads.allocate(alignUp(clipBytes, 16), storageOffsetAlignment);
        if (!draw->instances || !clipData) {
            prepared.unsupportedBatches += static_cast<uint32_t>(draw->batches.size());
            draw->batches.clear();
        } else {
            std::memset(clipData.mapped, 0, clipData.size);
            std::memcpy(clipData.mapped, clips.data(), clipBytes);
            draw->clips = descriptors.allocate(
                pipelines.clipLayout(),
                {DescriptorBinding::storageBuffer(0, clipData)}
            );
            draw->clipPipelineLayout = pipelines.pipelineLayout();
            if (draw->clips == VK_NULL_HANDLE) {
                prepared.unsupportedBatches += static_cast<uint32_t>(draw->batches.size());
                draw->batches.clear();
            }
        }
    }

    prepared.draw = [draw](VkCommandBuffer cmd, const DrawTarget &target, AuditRecord *audit) {
        if (draw->batches.empty() || !target.image) {
            return;
        }
        if (audit) {
            for (const void *readRoot : draw->auditReads) {
                audit->reads.push_back(readRoot);
            }
        }
        const uint32_t attachmentWidth = target.image->width();
        const uint32_t attachmentHeight = target.image->height();
        const uint32_t width = std::min(draw->scissorWidth, attachmentWidth);
        const uint32_t height = std::min(draw->scissorHeight, attachmentHeight);
        if (width == 0 || height == 0) {
            return;
        }

        VkRect2D runScissor{{0, 0}, {width, height}};
        vkCmdSetScissor(cmd, 0, 1, &runScissor);

        const bool setsViewport = width != target.width || height != target.height;
        if (setsViewport) {
            VkViewport viewport{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
            vkCmdSetViewport(cmd, 0, 1, &viewport);
        }

        const VkBuffer instanceBuf = draw->instances.buffer;
        const VkDeviceSize instanceOff = draw->instances.offset;
        vkCmdBindVertexBuffers(cmd, 0, 1, &instanceBuf, &instanceOff);
        vkCmdBindDescriptorSets(
            cmd,
            VK_PIPELINE_BIND_POINT_GRAPHICS,
            draw->clipPipelineLayout,
            0,
            1,
            &draw->clips,
            0,
            nullptr
        );

        const auto resolvePipeline = [&](const BatchDraw &batch) -> VkPipeline {
            if (target.passMode == RenderPassMode::standard || !draw->pipelines) {
                return batch.pipeline;
            }
            switch (batch.kind) {
                case BatchKind::plain:
                    return draw->pipelines->pipeline(
                        target.format,
                        batch.compositingMode,
                        batch.variant,
                        batch.solid,
                        batch.opaque,
                        batch.mipmapped,
                        target.passMode
                    );
                case BatchKind::shadow:
                    return draw->pipelines->shadowPipeline(
                        target.format,
                        batch.compositingMode,
                        batch.mesh,
                        target.passMode
                    );
                case BatchKind::colorMatrix:
                    return draw->pipelines->colorMatrixPipeline(
                        target.format,
                        batch.compositingMode,
                        batch.mipmapped,
                        target.passMode
                    );
                case BatchKind::gradient:
                    return draw->pipelines->gradientPipeline(
                        target.format,
                        batch.compositingMode,
                        target.passMode
                    );
                case BatchKind::mask:
                    return draw->pipelines->maskedPipeline(
                        target.format,
                        batch.compositingMode,
                        batch.mipmapped,
                        target.passMode
                    );
                case BatchKind::sdfEffect:
                    return draw->pipelines->sdfEffectPipeline(
                        target.format,
                        batch.compositingMode,
                        batch.sdfKind,
                        target.passMode
                    );
            }
            return batch.pipeline;
        };

        for (const BatchDraw &batch : draw->batches) {
            const VkPipeline activePipeline = resolvePipeline(batch);
            if (activePipeline == VK_NULL_HANDLE) {
                continue;
            }
            if (!batch.mesh) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, activePipeline);
                vkCmdBindDescriptorSets(
                    cmd,
                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                    batch.pipelineLayout,
                    1,
                    1,
                    &batch.source,
                    0,
                    nullptr
                );
                vkCmdDraw(cmd, 4, batch.instanceCount, 0, batch.firstInstance);
                continue;
            }
            const auto clampedEdge = [](double value, uint32_t limit) {
                return static_cast<uint32_t>(std::clamp(value, 0.0, static_cast<double>(limit)));
            };
            const uint32_t left = clampedEdge(batch.meshScissor[0], width);
            const uint32_t top = clampedEdge(batch.meshScissor[1], height);
            const uint32_t right = clampedEdge(batch.meshScissor[0] + batch.meshScissor[2], width);
            const uint32_t bottom = clampedEdge(batch.meshScissor[1] + batch.meshScissor[3], height);
            if (right <= left || bottom <= top) {
                continue;
            }

            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, activePipeline);
            vkCmdBindDescriptorSets(
                cmd,
                VK_PIPELINE_BIND_POINT_GRAPHICS,
                batch.pipelineLayout,
                1,
                1,
                &batch.source,
                0,
                nullptr
            );
            VkRect2D meshScissor{
                {static_cast<int32_t>(left), static_cast<int32_t>(top)},
                {right - left, bottom - top}
            };
            vkCmdSetScissor(cmd, 0, 1, &meshScissor);

            const VkBuffer vertexBuffers[2] = {batch.meshVertices.buffer, draw->instances.buffer};
            const VkDeviceSize vertexOffsets[2] = {batch.meshVertices.offset, draw->instances.offset};
            vkCmdBindVertexBuffers(cmd, 0, 2, vertexBuffers, vertexOffsets);
            vkCmdBindIndexBuffer(cmd, batch.meshIndices.buffer, batch.meshIndices.offset, VK_INDEX_TYPE_UINT16);
            vkCmdDrawIndexed(cmd, batch.indexCount, batch.instanceCount, 0, 0, batch.firstInstance);

            vkCmdBindVertexBuffers(cmd, 0, 1, &instanceBuf, &instanceOff);
            vkCmdSetScissor(cmd, 0, 1, &runScissor);
        }

        if (setsViewport) {
            VkViewport restoreViewport{
                0.0f,
                0.0f,
                static_cast<float>(target.width),
                static_cast<float>(target.height),
                0.0f,
                1.0f
            };
            vkCmdSetViewport(cmd, 0, 1, &restoreViewport);
        }
    };
    return prepared;
}

} // namespace ipr::vulkan
