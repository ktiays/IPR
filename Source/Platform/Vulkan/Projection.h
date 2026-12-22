//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "Vulkan/Composite.h"
#include "Vulkan/DescriptorArena.h"
#include "Vulkan/Device.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/ShaderModule.h"
#include "Vulkan/UploadArena.h"
#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>
#include <unordered_map>

namespace ipr::vulkan {

/// Storage-buffer layout of `Shaders/Projection.frag` parameters.
struct ProjectionParameters {
    uint32_t roundedClipCount = 0;
    std::array<uint32_t, 3> padding{};
    std::array<float, 4> inverseX{};
    std::array<float, 4> inverseY{};
    std::array<float, 4> inverseW{};
    std::array<float, 4> sourceFrame{};
    std::array<float, 4> atlasRect{};
    std::array<float, 4> sampleRect{};
    std::array<float, 4> clipRect{};
    std::array<float, 2> drawableSize{};
    std::array<float, 2> trailing{};
};
static_assert(sizeof(ProjectionParameters) == 144, "std430 layout of ProjectionParameters");

/// Full-screen perspective projection pipelines (`Shaders/Projection.*`).
class ProjectionPipelines {
public:
    ProjectionPipelines(Device &device, FrameEncoder &encoder);
    ~ProjectionPipelines();

    ProjectionPipelines(const ProjectionPipelines &) = delete;
    ProjectionPipelines &operator=(const ProjectionPipelines &) = delete;

    VkPipeline pipeline(VkFormat format);

    bool record(
        FrameEncoder &encoder,
        DescriptorArena &descriptors,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        CompositePipelines &samplers,
        const rendering::SurfaceRef &target,
        const rendering::ProjectionDraw &draw
    );

private:
    bool ensureInitialized();

    Device &device_;
    FrameEncoder &encoder_;
    bool initialized_ = false;
    ShaderModule vertex_;
    ShaderModule fragment_;
    VkDescriptorSetLayout clipLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout sourceLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::unordered_map<uint32_t, VkPipeline> pipelines_;
};

} // namespace ipr::vulkan
