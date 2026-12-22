//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RenderContent.h"
#include "Vulkan/Composite.h"
#include "Vulkan/DescriptorArena.h"
#include "Vulkan/Device.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/ShaderModule.h"
#include "Vulkan/UploadArena.h"
#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>

namespace ipr::vulkan {

/// Storage-buffer layout describing a pass's sampled input region (`Shaders/Filter.frag`, `VariableBlur`).
struct InputRegionData {
    std::array<float, 4> atlasRect{};
    std::array<float, 4> sampleRect{};
    std::array<float, 2> frameMin{};
    std::array<float, 2> frameMax{};
};
static_assert(sizeof(InputRegionData) == 48, "std430 layout of InputRegion");

/// Storage-buffer layout for in-place vibrant color matrix composition (`Shaders/VibrantComposite.frag`).
struct VibrantCompositeParameters {
    std::array<float, 4> coverageAtlasRect{};
    std::array<float, 4> coverageSampleRect{};
    std::array<float, 2> coverageFrameMin{};
    std::array<float, 2> coverageFrameMax{};
    std::array<float, 4> red{};
    std::array<float, 4> green{};
    std::array<float, 4> blue{};
    std::array<float, 4> alpha{};
    std::array<float, 4> bias{};
    std::array<float, 4> placement{};
    float clampLimit = 0;
    int32_t preservesHue = 0;
    int32_t hasCoverage = 0;
    uint32_t clipCount = 0;
};
static_assert(sizeof(VibrantCompositeParameters) == 160, "std430 layout of VibrantCompositeParameters");

bool inputRegion(const rendering::RenderContent &content, double renderScale, InputRegionData &region);

/// Full-screen pointwise filter pipelines (`Shaders/Filter.vert`, `Shaders/Filter.frag`).
class FilterPipelines {
public:
    enum class Kind : uint32_t {
        colorMatrix,
        opacityPair,
        alphaThreshold,
        alphaSmoothThreshold,
        displacementMap,
        vibrantColorMatrix,
        luminanceCurveMap,
        chromaticAberration,
        luminanceColorMap,
        luminanceCurveColorMatrix,
    };
    static constexpr uint32_t kKindCount = 10;

    struct BatchItem {
        rendering::SurfaceRef input;
        rendering::SurfaceRef secondary;
        std::span<const uint8_t> parameters;
        std::array<uint32_t, 4> viewport{};
    };

    FilterPipelines(Device &device, FrameEncoder &encoder);
    ~FilterPipelines();

    FilterPipelines(const FilterPipelines &) = delete;
    FilterPipelines &operator=(const FilterPipelines &) = delete;

    bool hasPipeline(Kind kind, VkFormat format) { return pipeline(kind, format) != VK_NULL_HANDLE; }

    void prepare(VkFormat format) {
        for (uint32_t kind = 0; kind < kKindCount; ++kind) {
            pipeline(static_cast<Kind>(kind), format);
        }
        if (device_.capabilities().supportsRasterizationOrderColorAttachmentAccess) {
            vibrantCompositePipeline(format, RenderPassMode::programmableBlend);
            if (device_.capabilities().supportsIndependentBlend) {
                vibrantCompositePipeline(format, RenderPassMode::cornerMaskAttachment);
            }
        }
    }

    bool recordVibrantComposite(
        FrameEncoder &encoder,
        size_t operation,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        VkFormat format,
        const VibrantCompositeParameters &parameters,
        std::span<const RoundedClipData> clips,
        const rendering::SurfaceRef &coverage,
        VkImageView placeholderCoverageView,
        std::array<uint32_t, 4> scissorRect
    );

    bool record(
        Kind kind,
        FrameEncoder &encoder,
        DescriptorArena &descriptors,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        const rendering::SurfaceRef &output,
        const rendering::SurfaceRef &input,
        const rendering::SurfaceRef &secondary,
        std::span<const uint8_t> parameters,
        std::optional<std::array<uint32_t, 4>> viewport = std::nullopt
    );

    bool recordBatch(
        Kind kind,
        FrameEncoder &encoder,
        DescriptorArena &descriptors,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        const rendering::SurfaceRef &output,
        std::span<const BatchItem> items
    );

private:
    bool ensureInitialized();
    VkPipeline pipeline(Kind kind, VkFormat format);
    VkPipeline vibrantCompositePipeline(VkFormat format, RenderPassMode passMode);

    Device &device_;
    FrameEncoder &encoder_;
    bool initialized_ = false;
    ShaderModule vertex_;
    std::array<ShaderModule, kKindCount> fragments_;
    ShaderModule vibrantCompositeFragment_;
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout vibrantCompositeLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout vibrantCompositePipelineLayout_ = VK_NULL_HANDLE;
    std::unordered_map<uint64_t, VkPipeline> pipelines_;
    std::unordered_map<uint64_t, VkPipeline> vibrantCompositePipelines_;
};

} // namespace ipr::vulkan
