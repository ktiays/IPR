//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/CompositeDraw.h"
#include "Vulkan/DescriptorArena.h"
#include "Vulkan/Device.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/Image.h"
#include "Vulkan/ShaderModule.h"
#include "Vulkan/UploadArena.h"
#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace ipr::vulkan {

/// Instance-stepped vertex attributes read by `Shaders/Composite.vert`.
struct CompositeInstanceData {
    std::array<float, 4> atlasRect;
    std::array<float, 4> sampleRect;
    std::array<float, 4> positionRect;
    std::array<float, 4> pieceRect;
    std::array<float, 4> pixelMap;
    std::array<float, 4> edgeCoverage;
    std::array<float, 4> tint;
    std::array<float, 2> localSize;
    float opacity;
    uint32_t clipOffset;
    uint32_t clipCount;
};
static_assert(sizeof(CompositeInstanceData) == 132, "CompositeInstanceData vertex layout");

/// Storage-buffer layout of one analytic rounded clip (`Shaders/RoundedClipCoverage.glsl`).
struct RoundedClipData {
    std::array<float, 4> bounds;
    std::array<float, 4> radii;
    std::array<float, 4> blendX;
    std::array<float, 4> blendY;
    std::array<std::array<float, 4>, 4> maskRegions;
    uint32_t continuous;
    uint32_t maskRegionCount;
    std::array<float, 2> scale;
};
static_assert(sizeof(RoundedClipData) == 144, "std430 layout of RoundedClip");

/// Storage-buffer layout of shadow draw uniforms (`Shaders/ShadowComposite.frag`).
struct ShadowParameters {
    std::array<float, 4> color;
    std::array<float, 8> coefficients;
    std::array<float, 4> sourceRect;
    uint32_t kind;
    uint32_t inverted;
    uint32_t punchout;
    uint32_t sourceKind;
    std::array<float, 4> sourceParameters;
    std::array<float, 4> meshTransform;
};
static_assert(sizeof(ShadowParameters) == 112, "std430 layout of ShadowParameters");

RoundedClipData roundedClipData(
    const rendering::RoundedClip &clip,
    double divisorX = 1.0,
    double divisorY = 1.0
);

/// Owns all Vulkan graphics pipelines, descriptor layouts, samplers, and placeholder image for
/// composite batches, layer/mesh shadows, inline color matrices, and inline SDF effects.
class CompositePipelines {
public:
    CompositePipelines(Device &device, FrameEncoder &encoder);
    ~CompositePipelines();

    CompositePipelines(const CompositePipelines &) = delete;
    CompositePipelines &operator=(const CompositePipelines &) = delete;

    bool prepare(VkFormat format);

    VkPipeline pipeline(
        VkFormat format,
        CompositingMode mode,
        rendering::CompositeVariant variant,
        bool solid,
        bool opaque,
        bool mipmapped = false,
        RenderPassMode passMode = RenderPassMode::standard
    );
    VkPipeline shadowPipeline(
        VkFormat format,
        CompositingMode mode,
        bool mesh,
        RenderPassMode passMode = RenderPassMode::standard
    );
    VkPipeline colorMatrixPipeline(
        VkFormat format,
        CompositingMode mode,
        bool mipmapped = false,
        RenderPassMode passMode = RenderPassMode::standard
    );
    VkPipeline gradientPipeline(
        VkFormat format,
        CompositingMode mode,
        RenderPassMode passMode = RenderPassMode::standard
    );
    VkPipeline maskedPipeline(
        VkFormat format,
        CompositingMode mode,
        bool mipmapped = false,
        RenderPassMode passMode = RenderPassMode::standard
    );
    VkPipeline sdfEffectPipeline(
        VkFormat format,
        CompositingMode mode,
        uint32_t kind,
        RenderPassMode passMode = RenderPassMode::standard
    );

    VkDescriptorSetLayout clipLayout() const { return clipLayout_; }
    VkDescriptorSetLayout sourceLayout() const { return sourceLayout_; }
    VkDescriptorSetLayout shadowLayout() const { return shadowSourceLayout_; }
    VkDescriptorSetLayout colorMatrixLayout() const { return colorMatrixSourceLayout_; }
    VkDescriptorSetLayout gradientLayout() const { return gradientSourceLayout_; }
    VkDescriptorSetLayout maskLayout() const { return maskSourceLayout_; }
    VkDescriptorSetLayout sdfEffectLayout(uint32_t kind) const { return sdfEffectSourceLayouts_[kind]; }

    VkPipelineLayout pipelineLayout() const { return layout_; }
    VkPipelineLayout shadowPipelineLayout() const { return shadowPipelineLayout_; }
    VkPipelineLayout colorMatrixPipelineLayout() const { return colorMatrixPipelineLayout_; }
    VkPipelineLayout gradientPipelineLayout() const { return gradientPipelineLayout_; }
    VkPipelineLayout maskPipelineLayout() const { return maskPipelineLayout_; }
    VkPipelineLayout sdfEffectPipelineLayout(uint32_t kind) const { return sdfEffectPipelineLayouts_[kind]; }

    VkSampler gaussianSampler(VkFormat sourceFormat = VK_FORMAT_R8_UNORM);
    VkSampler repeatingSampler(VkFormat sourceFormat = VK_FORMAT_R16G16B16A16_SFLOAT);
    VkSampler sampler(
        ContentFilter minification,
        ContentFilter magnification,
        bool mipmapped,
        VkFormat sourceFormat = VK_FORMAT_R8G8B8A8_UNORM
    ) const;

    VkImageView transparentView();
    VkImageView gradientNoiseView();
    VkSampler nearestSampler() const;

private:
    bool ensureInitialized();
    VkPipeline createExtendedPipeline(
        VkFormat format,
        CompositingMode mode,
        VkShaderModule fragmentModule,
        VkPipelineLayout pipelineLayout,
        const VkSpecializationInfo *fragmentSpecialization = nullptr,
        RenderPassMode passMode = RenderPassMode::standard
    );

    Device &device_;
    FrameEncoder &encoder_;
    bool initialized_ = false;

    ShaderModule compositeVert_;
    ShaderModule compositeFrag_;
    ShaderModule shadowMeshVert_;
    ShaderModule shadowFrag_;
    ShaderModule shadowMeshFrag_;
    ShaderModule colorMatrixFrag_;
    ShaderModule gradientFrag_;
    ShaderModule maskFrag_;
    std::array<ShaderModule, 4> sdfEffectFrags_;

    VkDescriptorSetLayout clipLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout sourceLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::unordered_map<uint64_t, VkPipeline> pipelines_;

    VkDescriptorSetLayout shadowSourceLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout shadowPipelineLayout_ = VK_NULL_HANDLE;
    std::unordered_map<uint64_t, VkPipeline> shadowPipelines_;
    VkSampler gaussianSampler_ = VK_NULL_HANDLE;
    VkSampler repeatingSampler_ = VK_NULL_HANDLE;

    VkDescriptorSetLayout colorMatrixSourceLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout colorMatrixPipelineLayout_ = VK_NULL_HANDLE;
    std::unordered_map<uint64_t, VkPipeline> colorMatrixPipelines_;

    VkDescriptorSetLayout gradientSourceLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout gradientPipelineLayout_ = VK_NULL_HANDLE;
    std::unordered_map<uint64_t, VkPipeline> gradientPipelines_;

    VkDescriptorSetLayout maskSourceLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout maskPipelineLayout_ = VK_NULL_HANDLE;
    std::unordered_map<uint64_t, VkPipeline> maskPipelines_;

    std::array<VkDescriptorSetLayout, 4> sdfEffectSourceLayouts_{};
    std::array<VkPipelineLayout, 4> sdfEffectPipelineLayouts_{};
    std::unordered_map<uint64_t, VkPipeline> sdfEffectPipelines_;

    std::shared_ptr<Image> transparent_;
    std::shared_ptr<Image> gradientNoise_;
};

struct PreparedCompositeRun {
    RenderDraw draw;
    std::vector<rendering::SurfaceRef> reads;
    uint32_t unsupportedBatches = 0;
};

PreparedCompositeRun prepareCompositeRun(
    const rendering::CompositeRun &run,
    std::span<const rendering::CompositeBatch> batches,
    VkFormat format,
    CompositePipelines &pipelines,
    DescriptorArena &descriptors,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment
);

} // namespace ipr::vulkan
