//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/GlassDraw.h"
#include "Vulkan/Filters/BlurPassEncoder.h"
#include "Vulkan/Filters/VariableBlur.h"
#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>

namespace ipr::vulkan {

/// Glass background and foreground full-screen pipelines (`Shaders/Glass.*`).
class GlassPipelines {
public:
    GlassPipelines(Device &device, FrameEncoder &encoder);
    ~GlassPipelines();

    GlassPipelines(const GlassPipelines &) = delete;
    GlassPipelines &operator=(const GlassPipelines &) = delete;

    void prepare(VkFormat format) {
        pipeline(Kind::background, format);
        pipeline(Kind::backgroundSDF, format);
        pipeline(Kind::foreground, format);
        pipeline(Kind::foregroundSDF, format);
    }

    rendering::SurfaceRef drawBackground(
        BlurContext &context,
        VariableBlurPipelines &chains,
        const rendering::GlassBackgroundFilterDraw &draw,
        size_t width,
        size_t height,
        VkFormat format,
        std::string &failure
    );

    rendering::SurfaceRef drawForeground(
        BlurContext &context,
        const rendering::GlassForegroundFilterDraw &draw,
        size_t width,
        size_t height,
        VkFormat format,
        std::string &failure
    );

private:
    enum class Kind : uint32_t {
        background = 0,
        backgroundSDF = 1,
        foreground = 2,
        foregroundSDF = 3,
    };

    bool ensureInitialized();
    VkPipeline pipeline(Kind kind, VkFormat format);

    rendering::SurfaceRef record(
        BlurContext &context,
        VkPipeline pipeline,
        const rendering::SurfaceRef &source,
        const rendering::SurfaceRef &shape,
        std::span<const BufferAllocation> buffers,
        size_t width,
        size_t height,
        VkFormat format
    );

    Device &device_;
    FrameEncoder &encoder_;
    bool initialized_ = false;
    ShaderModule vertex_;
    std::array<ShaderModule, 4> fragments_;
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    std::unordered_map<uint64_t, VkPipeline> pipelines_;
};

} // namespace ipr::vulkan
