//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Path/PathTopology.h"
#include "Vulkan/DescriptorArena.h"
#include "Vulkan/Device.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/ShaderModule.h"
#include "Vulkan/UploadArena.h"
#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>
#include <span>

namespace ipr::vulkan {

/// Parameters of `Shaders/PathField.comp` (`std430` layout).
struct PathFieldParameters {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t segmentCount = 0;
    uint32_t rowTexels = 0;
    std::array<float, 2> origin{0, 0};
    std::array<float, 2> padding{0, 0};
    std::array<float, 4> fillColor{0, 0, 0, 0};
    std::array<float, 4> strokeColor{0, 0, 0, 0};
};
static_assert(sizeof(PathFieldParameters) == 64, "std430 layout of PathFieldParameters");

/// Rasterizes prepared path segments into an atlas slot via `Shaders/PathField.comp` followed by a
/// buffer-to-image transfer in frame order.
class PathFieldRasterizer {
public:
    explicit PathFieldRasterizer(Device &device);
    ~PathFieldRasterizer();

    PathFieldRasterizer(const PathFieldRasterizer &) = delete;
    PathFieldRasterizer &operator=(const PathFieldRasterizer &) = delete;

    static bool supportsFormat(VkFormat format);

    bool record(
        FrameEncoder &encoder,
        DescriptorArena &descriptors,
        UploadArena &uploads,
        UploadArena &scratch,
        uint32_t storageOffsetAlignment,
        std::span<const path::PathSegment> segments,
        PathFieldParameters parameters,
        const rendering::SurfaceRef &target,
        uint32_t x,
        uint32_t y
    );

private:
    bool ensureInitialized();
    VkPipeline pipeline(VkFormat format);

    Device &device_;
    bool initialized_ = false;
    ShaderModule shader_;
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    std::array<VkPipeline, 4> pipelines_{};
};

} // namespace ipr::vulkan
