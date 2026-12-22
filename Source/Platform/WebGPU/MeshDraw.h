//
//  Created by ktiays on 2026/11/14.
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

/// The parameters of `Shaders/MeshDraw.wgsl` (Metal's `shader::MeshUniforms`), in WGSL's storage layout.
struct MeshParameters {
    std::array<std::array<float, 4>, 4> matrix{};
    std::array<float, 4> textureClamp{};
    std::array<std::array<float, 4>, 4> clipPlanes{};
    uint32_t clipPlaneCount = 0;
    std::array<uint32_t, 3> padding{};
};
static_assert(sizeof(MeshParameters) == 160, "WGSL's storage layout of MeshParameters");

/// A vertex of `Shaders/MeshDraw.wgsl` (Metal's `shader::MeshVertex`), in WGSL's storage layout.
struct MeshVertexData {
    std::array<float, 4> position{};
    std::array<float, 2> texcoord{};
    std::array<float, 2> padding{};
};
static_assert(sizeof(MeshVertexData) == 32, "WGSL's storage layout of MeshVertex");

/// Meshed layers (`rendering::MeshDraw`, Metal's `encodeMesh`): one render pass that clears the target and
/// draws the mesh's triangles over the group, blended premultiplied source over, within the draw's scissor.
class MeshPipelines {
public:
    explicit MeshPipelines(WGPUDevice device);
    MeshPipelines(const MeshPipelines &) = delete;
    MeshPipelines &operator=(const MeshPipelines &) = delete;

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
        const rendering::MeshDraw &draw
    );

private:
    WGPUDevice device_;
    ShaderModuleHandle shader_;
    BindGroupLayoutHandle bindingLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> layout_;
    std::unordered_map<uint32_t, RenderPipelineHandle> pipelines_;
};

} // namespace ipr::webgpu
