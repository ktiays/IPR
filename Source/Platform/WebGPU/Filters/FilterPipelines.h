//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RenderContent.h"
#include "WebGPU/BindGroupCache.h"
#include "WebGPU/FrameEncoder.h"
#include "WebGPU/Handle.h"
#include "WebGPU/PipelinePreparation.h"
#include "WebGPU/UploadArena.h"
#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>

namespace ipr::webgpu {

/// Metal's `shader::InputRegion` in WGSL's storage layout: how a pass reads an entry's region.
struct InputRegionData {
    std::array<float, 4> atlasRect{};
    std::array<float, 4> sampleRect{};
    std::array<float, 2> frameMin{};
    std::array<float, 2> frameMax{};
};
static_assert(sizeof(InputRegionData) == 48, "WGSL's storage layout of InputRegion");

/// The region `content` covers, expressed for a pass at `renderScale` (Metal's `contentRegion`): the
/// frame in target pixels, the atlas and sample rects normalized. False when it covers no pixel.
bool inputRegion(const rendering::RenderContent &content, double renderScale, InputRegionData &region);

/// The passes of `Shaders/Filters.wgsl`: the color-matrix node and the pointwise filters, each a
/// full-screen draw over the frame's raster into a surface of its own.
class FilterPipelines {
public:
    enum class Kind : uint32_t {
        colorMatrix,
        opacityPair,
        alphaThreshold,
        alphaSmoothThreshold,
        displacementMap,
        vibrantColorMatrix,
        luminanceCurveMap,
        chromaticAberration,
        luminanceColorMap,
        luminanceCurveColorMatrix,
    };
    static constexpr uint32_t kKindCount = 10;

    explicit FilterPipelines(WGPUDevice device);
    FilterPipelines(const FilterPipelines &) = delete;
    FilterPipelines &operator=(const FilterPipelines &) = delete;

    /// Whether the pass of `kind` can draw into `format`.
    bool hasPipeline(Kind kind, WGPUTextureFormat format) { return pipeline(kind, format) != nullptr; }
    void prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation);
    struct BatchItem {
        rendering::SurfaceRef input;
        rendering::SurfaceRef secondary;
        std::span<const uint8_t> parameters;
        std::array<uint32_t, 4> viewport{};
    };

    /// Records the pass of `kind` into the cleared `output`. The inputs are `input`, the
    /// `secondary` input (a map or a mask; the input again when there is none) and `parameters`, the
    /// pass's parameter struct. False (nothing recorded) without a pipeline or upload memory.
    bool record(
        Kind kind,
        FrameEncoder &encoder,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        const rendering::SurfaceRef &output,
        const rendering::SurfaceRef &input,
        const rendering::SurfaceRef &secondary,
        std::span<const uint8_t> parameters
    );
    /// Records `items` of `kind` into the cleared `output` in one render pass, each item restricted
    /// to its `viewport` and scissor rectangle. False (nothing recorded) on any missing resource.
    bool recordBatch(
        Kind kind,
        FrameEncoder &encoder,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        const rendering::SurfaceRef &output,
        std::span<const BatchItem> items
    );
    BindGroupCache &bindGroups() { return bindGroups_; }

private:
    WGPURenderPipeline pipeline(Kind kind, WGPUTextureFormat format);

    WGPUDevice device_;
    ShaderModuleHandle shader_;
    SamplerHandle sampler_;
    std::array<BindGroupLayoutHandle, kKindCount> layouts_;
    std::array<Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef>, kKindCount> pipelineLayouts_;
    std::unordered_map<uint64_t, RenderPipelineHandle> pipelines_;
    BindGroupCache bindGroups_;
};

} // namespace ipr::webgpu
