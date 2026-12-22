//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "WebGPU/Composite.h"
#include "WebGPU/FrameEncoder.h"
#include "WebGPU/Handle.h"
#include "WebGPU/PipelinePreparation.h"
#include "WebGPU/UploadArena.h"
#include <array>
#include <cstdint>
#include <unordered_map>

namespace ipr::webgpu {

/// The parameters of `Shaders/Projection.wgsl` (Metal's `shader::ProjectionUniforms`), in WGSL's
/// storage layout.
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
static_assert(sizeof(ProjectionParameters) == 144, "WGSL's storage layout of ProjectionParameters");

/// Perspective layers (`rendering::ProjectionDraw`, Metal's `encodeProjection`): one render pass that
/// clears the target and draws the source through the inverse homography, its rounded clips applied.
class ProjectionPipelines {
public:
    explicit ProjectionPipelines(WGPUDevice device);
    ProjectionPipelines(const ProjectionPipelines &) = delete;
    ProjectionPipelines &operator=(const ProjectionPipelines &) = delete;

    /// The pipeline drawing into `format`; null when it cannot be created.
    WGPURenderPipeline pipeline(WGPUTextureFormat format);
    void prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation);
    /// Records `draw` into `target`. False (nothing recorded) without a pipeline, a source surface or
    /// upload memory.
    bool record(
        FrameEncoder &encoder,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        CompositePipelines &samplers,
        const rendering::SurfaceRef &target,
        const rendering::ProjectionDraw &draw
    );

private:
    WGPUDevice device_;
    ShaderModuleHandle shader_;
    BindGroupLayoutHandle clipLayout_;
    BindGroupLayoutHandle sourceLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> layout_;
    std::unordered_map<uint32_t, RenderPipelineHandle> pipelines_;
};

} // namespace ipr::webgpu
