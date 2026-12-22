//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Path/PathTopology.h"
#include "WebGPU/FrameEncoder.h"
#include "WebGPU/Handle.h"
#include "WebGPU/PipelinePreparation.h"
#include "WebGPU/UploadArena.h"
#include <array>
#include <cstdint>
#include <span>

namespace ipr::webgpu {

/// The parameters of `Shaders/PathField.wgsl` (Metal's `shader::PathFieldParams`, with the output
/// written as rows of a buffer).
struct PathFieldParameters {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t segmentCount = 0;
    uint32_t rowTexels = 0;
    /// The path pixel written at the raster's first texel: a region of a larger raster in place.
    std::array<float, 2> origin{0, 0};
    std::array<float, 2> padding{0, 0};
    /// Premultiplied colors.
    std::array<float, 4> fillColor{0, 0, 0, 0};
    std::array<float, 4> strokeColor{0, 0, 0, 0};
};
static_assert(sizeof(PathFieldParameters) == 64, "WGSL's storage layout of Parameters");

/// Rasterizes prepared path segments into an atlas slot (Metal's `PathFieldKernel` with the content's
/// staging): a compute dispatch of `Shaders/PathField.wgsl` writes the raster's rows into frame scratch
/// memory in the atlas's format, and a copy writes them into the slot, both in frame order.
class PathFieldRasterizer {
public:
    explicit PathFieldRasterizer(WGPUDevice device);
    PathFieldRasterizer(const PathFieldRasterizer &) = delete;
    PathFieldRasterizer &operator=(const PathFieldRasterizer &) = delete;

    /// Whether the kernel writes rows of `format` (the atlas formats: BGRA8 unorm, RGBA16 unorm and float).
    static bool supportsFormat(WGPUTextureFormat format);

    void prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation);

    /// Records the raster of `segments` (`parameters`' width, height, origin and colors) into the
    /// `width` × `height` texels of `target` at (`x`, `y`). False (nothing recorded) when the format is
    /// not an atlas format or memory cannot be allocated.
    bool record(
        FrameEncoder &encoder,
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
    WGPUComputePipeline pipeline(WGPUTextureFormat format);

    WGPUDevice device_;
    ShaderModuleHandle shader_;
    BindGroupLayoutHandle layout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> pipelineLayout_;
    std::array<Handle<WGPUComputePipeline, wgpuComputePipelineRelease, wgpuComputePipelineAddRef>, 3> pipelines_;
};

} // namespace ipr::webgpu
