//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/GlassDraw.h"
#include "WebGPU/BindGroupCache.h"
#include "WebGPU/Filters/BlurPassEncoder.h"
#include "WebGPU/Filters/VariableBlur.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ipr::webgpu {

/// Glass background and foreground optical pipelines (`Shaders/Glass.wgsl`).
class GlassPipelines {
public:
    explicit GlassPipelines(WGPUDevice device);
    GlassPipelines(const GlassPipelines &) = delete;
    GlassPipelines &operator=(const GlassPipelines &) = delete;

    rendering::SurfaceRef drawBackground(
        BlurContext &context,
        VariableBlurPipelines &chains,
        const rendering::GlassBackgroundFilterDraw &draw,
        size_t width,
        size_t height,
        WGPUTextureFormat format,
        std::string &failure
    );

    rendering::SurfaceRef drawForeground(
        BlurContext &context,
        const rendering::GlassForegroundFilterDraw &draw,
        size_t width,
        size_t height,
        WGPUTextureFormat format,
        std::string &failure
    );

    void prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation);
    BindGroupCache &bindGroups() { return bindGroups_; }

private:
    enum class Kind : uint32_t {
        background,
        backgroundSDF,
        foreground,
        foregroundSDF,
    };

    WGPURenderPipeline pipeline(Kind kind, WGPUTextureFormat format);
    rendering::SurfaceRef record(
        BlurContext &context,
        WGPURenderPipeline pipeline,
        WGPUBindGroupLayout layout,
        const rendering::SurfaceRef &source,
        const rendering::SurfaceRef &shape,
        const std::vector<std::pair<uint32_t, UploadAllocation>> &buffers,
        size_t width,
        size_t height,
        WGPUTextureFormat format
    );

    WGPUDevice device_;
    ShaderModuleHandle shader_;
    SamplerHandle mipmapLinear_;
    SamplerHandle mipmapNearest_;
    BindGroupLayoutHandle backgroundLayout_;
    BindGroupLayoutHandle foregroundLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> backgroundPipelineLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> foregroundPipelineLayout_;
    std::unordered_map<uint64_t, RenderPipelineHandle> pipelines_;
    BindGroupCache bindGroups_;
};

} // namespace ipr::webgpu
