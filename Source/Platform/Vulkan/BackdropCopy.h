//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "Vulkan/DescriptorArena.h"
#include "Vulkan/Device.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/ShaderModule.h"
#include "Vulkan/UploadArena.h"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <unordered_map>

namespace ipr::vulkan {

/// Render-form backdrop capture copy pipelines (`Shaders/BackdropCopy.*`).
class BackdropCopyPipelines {
public:
    BackdropCopyPipelines(Device &device, FrameEncoder &encoder);
    ~BackdropCopyPipelines();

    BackdropCopyPipelines(const BackdropCopyPipelines &) = delete;
    BackdropCopyPipelines &operator=(const BackdropCopyPipelines &) = delete;

    void prepare(VkFormat format) {
        for (const rendering::BackdropDownsampleMode mode : {
                 rendering::BackdropDownsampleMode::None,
                 rendering::BackdropDownsampleMode::FourTaps,
                 rendering::BackdropDownsampleMode::SixteenTaps,
             }) {
            pipeline(mode, format);
        }
    }

    bool record(
        FrameEncoder &encoder,
        DescriptorArena &descriptors,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        const rendering::BackdropCopy &copy
    );

private:
    bool ensureInitialized();
    VkPipeline pipeline(rendering::BackdropDownsampleMode mode, VkFormat format);

    Device &device_;
    FrameEncoder &encoder_;
    bool initialized_ = false;
    ShaderModule vertex_;
    ShaderModule fragment_;
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    std::unordered_map<uint64_t, VkPipeline> pipelines_;
};

} // namespace ipr::vulkan
