//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/CornerMask/CornerMaskDraw.h"
#include "Vulkan/DescriptorArena.h"
#include "Vulkan/Device.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/ShaderModule.h"
#include "Vulkan/UploadArena.h"
#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ipr::vulkan {

/// Storage-buffer layout of `CornerMaskParameters` (`Shaders/CornerMask*.frag`).
struct CornerMaskParameters {
    std::array<float, 4> projection{};
    std::array<float, 2> blend{};
    uint32_t continuous = 0;
    uint32_t clampsCoordinates = 0;
};
static_assert(sizeof(CornerMaskParameters) == 32, "std430 layout of CornerMaskParameters");

/// Packed and aliased corner mask save/copy/restore pipelines.
class CornerMaskPipelines {
public:
    CornerMaskPipelines(Device &device, FrameEncoder &encoder);
    ~CornerMaskPipelines();

    CornerMaskPipelines(const CornerMaskPipelines &) = delete;
    CornerMaskPipelines &operator=(const CornerMaskPipelines &) = delete;

    bool hasPipelines(VkFormat format);
    bool hasAliasedPipelines(VkFormat format);
    bool hasPackedPipelines(VkFormat format, rendering::CornerMaskRestore restore);

    bool recordSave(
        FrameEncoder &encoder,
        DescriptorArena &descriptors,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        const rendering::SurfaceRef &destination,
        const rendering::SurfaceRef &saved,
        const std::vector<rendering::CornerMaskSave> &saves
    );

    bool recordCopy(
        FrameEncoder &encoder,
        size_t operation,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        const rendering::CornerMaskDraw &draw,
        VkFormat format
    );

    bool recordRestore(
        FrameEncoder &encoder,
        size_t operation,
        DescriptorArena &descriptors,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        const rendering::CornerMaskDraw &draw,
        const rendering::SurfaceRef &saved,
        VkFormat format
    );

private:
    enum class Kind : uint32_t {
        save,
        multiply,
        add,
        copy,
        attachmentRestore,
        textureRestore,
    };

    bool ensureInitialized();
    VkPipeline pipeline(Kind kind, VkFormat format, RenderPassMode passMode = RenderPassMode::standard);

    Device &device_;
    FrameEncoder &encoder_;
    bool initialized_ = false;
    ShaderModule saveVert_;
    ShaderModule saveFrag_;
    ShaderModule restoreVert_;
    ShaderModule multiplyFrag_;
    ShaderModule addFrag_;
    ShaderModule copyFrag_;
    ShaderModule attachmentRestoreFrag_;
    ShaderModule textureRestoreFrag_;
    VkDescriptorSetLayout saveLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout restoreLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout copyLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout attachmentRestoreLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout textureRestoreLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout savePipelineLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout restorePipelineLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout copyPipelineLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout attachmentRestorePipelineLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout textureRestorePipelineLayout_ = VK_NULL_HANDLE;
    std::unordered_map<uint64_t, VkPipeline> pipelines_;
};

} // namespace ipr::vulkan
