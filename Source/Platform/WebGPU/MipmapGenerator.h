//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGPU/BindGroupCache.h"
#include "WebGPU/Handle.h"
#include "WebGPU/PipelinePreparation.h"
#include "WebGPU/Texture.h"
#include <unordered_map>

namespace ipr::webgpu {

/// Generates a texture's mipmap levels from level 0, as `BlitStepKind::generateMipmaps` and
/// `encodeMipmapChain` ask. WebGPU has no
/// mipmap generation, so each level is one render pass reading the level above: every texel is the
/// mean of the 2 × 2 block above it, clamped at an odd edge. That is the linear filter's result for
/// even sizes, and `textureLoad` keeps it valid for 32-bit float formats, which filter only with the
/// `float32-filterable` feature. The `mipmapGeneration` transition covers the whole chain; the
/// per-level passes are the backend's own work inside that operation.
class MipmapGenerator {
public:
    explicit MipmapGenerator(WGPUDevice device);
    MipmapGenerator(const MipmapGenerator &) = delete;
    MipmapGenerator &operator=(const MipmapGenerator &) = delete;

    /// Creates the pipeline for `format` ahead of the first frame that needs it: a pipeline created
    /// inside a frame stalls it.
    bool prepare(WGPUTextureFormat format);
    void prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation);
    /// Encodes every level of `texture` after level 0 into `encoder`. False (nothing encoded) when the
    /// texture has one level, lacks the usages, or its format has no pipeline.
    bool encode(WGPUCommandEncoder encoder, Texture &texture);
    BindGroupCache &bindGroups() { return bindGroups_; }

private:
    WGPURenderPipeline pipeline(WGPUTextureFormat format);

    WGPUDevice device_;
    ShaderModuleHandle shader_;
    BindGroupLayoutHandle bindGroupLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> pipelineLayout_;
    std::unordered_map<uint32_t, RenderPipelineHandle> pipelines_;
    BindGroupCache bindGroups_;
};

} // namespace ipr::webgpu
