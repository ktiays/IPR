//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "WebGPU/BindGroupCache.h"
#include "WebGPU/FrameEncoder.h"
#include "WebGPU/Handle.h"
#include "WebGPU/PipelinePreparation.h"
#include "WebGPU/UploadArena.h"
#include <cstdint>
#include <unordered_map>

namespace ipr::webgpu {

/// The render form of a backdrop capture's copy (`Shaders/BackdropCopy.wgsl`; Metal's
/// `LayerRenderer::encodeBackdropCopy`). WebGPU has no image blocks, so Core never asks for the compute
/// form (`DrawListBackend::supportsImageBlocks`).
class BackdropCopyPipelines {
public:
    explicit BackdropCopyPipelines(WGPUDevice device);
    BackdropCopyPipelines(const BackdropCopyPipelines &) = delete;
    BackdropCopyPipelines &operator=(const BackdropCopyPipelines &) = delete;

    /// Records `copy`: one pass that clears its surface and draws its triangles with the selected
    /// copy or downsample pipeline, unblended. False (nothing recorded) for the compute form, a missing
    /// surface or pipeline, or no upload memory.
    bool record(FrameEncoder &encoder, UploadArena &uploads, uint32_t storageOffsetAlignment, const rendering::BackdropCopy &copy);
    void prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation);
    BindGroupCache &bindGroups() { return bindGroups_; }

private:
    WGPURenderPipeline pipeline(rendering::BackdropDownsampleMode mode, WGPUTextureFormat format);

    WGPUDevice device_;
    ShaderModuleHandle shader_;
    SamplerHandle linear_;
    SamplerHandle nearest_;
    BindGroupLayoutHandle layout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> pipelineLayout_;
    std::unordered_map<uint64_t, RenderPipelineHandle> pipelines_;
    BindGroupCache bindGroups_;
};

} // namespace ipr::webgpu
