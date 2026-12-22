//
//  Created by ktiays on 2026/11/17.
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

/// Storage-buffer layout of `Shaders/MeshDraw.vert` and `Shaders/MeshDraw.frag` (`shader::MeshUniforms`).
struct MeshParameters {
    std::array<std::array<float, 4>, 4> matrix{};
    std::array<float, 4> textureClamp{};
    std::array<std::array<float, 4>, 4> clipPlanes{};
    uint32_t clipPlaneCount = 0;
    std::array<uint32_t, 3> padding{};
};
static_assert(sizeof(MeshParameters) == 160, "std430 layout of MeshParameters");

/// Storage-buffer layout of one mesh vertex (`shader::MeshVertex`).
struct MeshVertexData {
    std::array<float, 4> position{};
    std::array<float, 2> texcoord{};
    std::array<float, 2> padding{};
};
static_assert(sizeof(MeshVertexData) == 32, "std430 layout of MeshVertex");

/// Meshed layers (`rendering::MeshDraw`, Metal's `encodeMesh`): one render pass that clears the target and
/// draws the mesh's triangles over the group, blended premultiplied source over, within the draw's scissor.
class MeshPipelines {
public:
    MeshPipelines(Device &device, FrameEncoder &encoder);
    ~MeshPipelines();

    MeshPipelines(const MeshPipelines &) = delete;
    MeshPipelines &operator=(const MeshPipelines &) = delete;

    VkPipeline pipeline(VkFormat format);

    bool record(
        FrameEncoder &encoder,
        DescriptorArena &descriptors,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        CompositePipelines &samplers,
        const rendering::SurfaceRef &target,
        const rendering::MeshDraw &draw
    );

private:
    bool ensureInitialized();

    Device &device_;
    FrameEncoder &encoder_;
    bool initialized_ = false;
    ShaderModule vertex_;
    ShaderModule fragment_;
    VkDescriptorSetLayout bindingLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::unordered_map<uint32_t, VkPipeline> pipelines_;
};

} // namespace ipr::vulkan
