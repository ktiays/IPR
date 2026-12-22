//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/CompositeDraw.h"
#include "WebGPU/BindGroupCache.h"
#include "WebGPU/FrameEncoder.h"
#include "WebGPU/Handle.h"
#include "WebGPU/PipelinePreparation.h"
#include "WebGPU/UploadArena.h"
#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace ipr::webgpu {

/// One composite instance as `Shaders/Composite.wgsl` reads it, an instance-stepped vertex buffer
/// (Metal's `shader::InstanceData`). All rects are (minX, minY, maxX, maxY).
struct CompositeInstanceData {
    std::array<float, 4> atlasRect;
    std::array<float, 4> sampleRect;
    std::array<float, 4> positionRect;
    std::array<float, 4> pieceRect;
    std::array<float, 4> pixelMap;
    std::array<float, 4> edgeCoverage;
    std::array<float, 4> tint;
    std::array<float, 2> localSize;
    float opacity;
    uint32_t clipOffset;
    uint32_t clipCount;
};
static_assert(sizeof(CompositeInstanceData) == 132, "the composite vertex layout");

/// One rounded clip as `Shaders/Composite.wgsl` reads it from a storage buffer (Metal's
/// `shader::RoundedClipData`), in WGSL's storage layout.
struct RoundedClipData {
    std::array<float, 4> bounds;
    std::array<float, 4> radii;
    std::array<float, 4> blendX;
    std::array<float, 4> blendY;
    std::array<std::array<float, 4>, 4> maskRegions;
    uint32_t continuous;
    uint32_t maskRegionCount;
    std::array<float, 2> scale;
};
static_assert(sizeof(RoundedClipData) == 144, "WGSL's storage layout of RoundedClip");

/// The parameters of a shadow batch as `Shaders/ShadowComposite.wgsl` reads them (Metal's
/// `shader::LayerShadowUniforms`, with the mesh's position transform), in WGSL's storage layout.
struct ShadowParameters {
    std::array<float, 4> color;
    std::array<float, 8> coefficients;
    std::array<float, 4> sourceRect;
    uint32_t kind;
    uint32_t inverted;
    uint32_t punchout;
    uint32_t sourceKind;
    std::array<float, 4> sourceParameters;
    std::array<float, 4> meshTransform;
};
static_assert(sizeof(ShadowParameters) == 112, "WGSL's storage layout of ShadowParameters");

/// One clip's shader data, its scale divided by `divisor` (Metal's `roundedClipData`).
RoundedClipData roundedClipData(const rendering::RoundedClip &clip, double divisorX = 1, double divisorY = 1);

/// The composite pipelines: one shader module, and a
/// pipeline per target format, compositing mode, variant and solid fill, chosen through the module's
/// override constants, plus the unblended plain pipelines of opaque instances. Also the samplers of
/// content filters and the transparent texture solid fills bind.
class CompositePipelines {
public:
    explicit CompositePipelines(WGPUDevice device);
    CompositePipelines(const CompositePipelines &) = delete;
    CompositePipelines &operator=(const CompositePipelines &) = delete;

    /// Creates the common composite pipelines of `format` synchronously ahead of the first frame.
    bool prepare(WGPUTextureFormat format);
    /// Queues asynchronous creation of every composite, shadow, color-matrix, gradient, mask and SDF
    /// effect pipeline of `format`, and warms the shared samplers and static textures.
    void prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation);
    /// The pipeline of one batch key; null when it cannot be created (reported by the device).
    /// `opaque` selects the unblended plain pipeline (`CompositeBatchKey::opaque`).
    WGPURenderPipeline pipeline(
        WGPUTextureFormat format,
        CompositingMode mode,
        rendering::CompositeVariant variant,
        bool solid,
        bool opaque
    );
    /// The pipeline of a shadow batch (`CompositeBatchKey::shadowDraw`): the composite form, or the
    /// indexed mesh of an analytic punchout. Null when it cannot be created.
    WGPURenderPipeline shadowPipeline(WGPUTextureFormat format, CompositingMode mode, bool mesh);
    WGPUBindGroupLayout clipLayout() const { return clipLayout_.get(); }
    WGPUBindGroupLayout sourceLayout() const { return sourceLayout_.get(); }
    WGPUBindGroupLayout shadowLayout() const { return shadowSourceLayout_.get(); }
    /// The pipeline of a batch whose entries end in a color matrix drawn into the destination
    /// (`CompositeBatchKey::colorMatrixDraw`); null when it cannot be created.
    WGPURenderPipeline colorMatrixPipeline(WGPUTextureFormat format, CompositingMode mode);
    WGPUBindGroupLayout colorMatrixLayout() const { return colorMatrixSourceLayout_.get(); }
    /// The pipeline of a gradient layer's fill (`CompositeBatchKey::gradientDraw`); null when it cannot be
    /// created.
    WGPURenderPipeline gradientPipeline(WGPUTextureFormat format, CompositingMode mode);
    WGPUBindGroupLayout gradientLayout() const { return gradientSourceLayout_.get(); }
    /// The pipeline of a masked layer's entry (`CompositeBatchKey::maskDraw`); null when it cannot be created.
    WGPURenderPipeline maskedPipeline(WGPUTextureFormat format, CompositingMode mode);
    WGPUBindGroupLayout maskLayout() const { return maskSourceLayout_.get(); }
    /// Linear sampling that repeats: a conic gradient's colour map.
    WGPUSampler repeatingSampler();
    /// The gradient dither's noise tile (`rendering::gradientNoiseTexels`), a 32 × 32 BGRA8 texture written
    /// through the device's queue when first asked for; null when it cannot be created.
    WGPUTextureView gradientNoiseView();
    /// The pipeline of one operation of an SDF effect drawn in the destination (`CompositeBatchKey::
    /// sdfEffectDraw`; `kind` as `SDFEffectOperationData::kind`); null when it cannot be created.
    WGPURenderPipeline sdfEffectPipeline(WGPUTextureFormat format, CompositingMode mode, uint32_t kind);
    WGPUBindGroupLayout sdfEffectLayout(uint32_t kind) const { return sdfEffectSourceLayouts_[kind].get(); }
    /// The rectangle shadow's Gaussian lookup sampler: linear with mipmaps, anisotropy 8.
    WGPUSampler gaussianSampler();
    /// Clamp-to-edge sampling with a content's filters: nearest or linear on each side, and a linear
    /// mip filter only for a trilinear minification of a mipmapped texture (Metal's content samplers).
    WGPUSampler sampler(ContentFilter minification, ContentFilter magnification, bool mipmapped);
    /// A transparent 1 × 1 texture for the source a solid fill binds but does not sample.
    WGPUTextureView transparentView();
    BindGroupCache &bindGroups() { return bindGroups_; }

private:
    WGPUDevice device_;
    BindGroupCache bindGroups_;
    ShaderModuleHandle shader_;
    BindGroupLayoutHandle clipLayout_;
    BindGroupLayoutHandle sourceLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> layout_;
    std::unordered_map<uint64_t, RenderPipelineHandle> pipelines_;
    ShaderModuleHandle shadowShader_;
    BindGroupLayoutHandle shadowSourceLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> shadowPipelineLayout_;
    std::unordered_map<uint64_t, RenderPipelineHandle> shadowPipelines_;
    SamplerHandle gaussianSampler_;
    ShaderModuleHandle colorMatrixShader_;
    BindGroupLayoutHandle colorMatrixSourceLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> colorMatrixPipelineLayout_;
    std::unordered_map<uint64_t, RenderPipelineHandle> colorMatrixPipelines_;
    ShaderModuleHandle gradientShader_;
    BindGroupLayoutHandle gradientSourceLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> gradientPipelineLayout_;
    std::unordered_map<uint64_t, RenderPipelineHandle> gradientPipelines_;
    ShaderModuleHandle maskShader_;
    BindGroupLayoutHandle maskSourceLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> maskPipelineLayout_;
    std::unordered_map<uint64_t, RenderPipelineHandle> maskPipelines_;
    SamplerHandle repeatingSampler_;
    TextureHandle gradientNoise_;
    TextureViewHandle gradientNoiseView_;
    ShaderModuleHandle sdfEffectShader_;
    std::array<BindGroupLayoutHandle, 4> sdfEffectSourceLayouts_;
    std::array<Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef>, 4> sdfEffectPipelineLayouts_;
    std::unordered_map<uint64_t, RenderPipelineHandle> sdfEffectPipelines_;
    std::array<SamplerHandle, 8> samplers_;
    TextureHandle transparent_;
    TextureViewHandle transparentView_;
};

/// A composite run prepared for its pass: the draw that encodes it, and the surfaces it samples.
struct PreparedCompositeRun {
    RenderDraw draw;
    std::vector<rendering::SurfaceRef> reads;
    /// Batches this backend could not prepare (no pipeline, texture or upload space); each is reported and
    /// left out of the draw.
    uint32_t unsupportedBatches = 0;
};

/// Prepares the draw of a composite run from the run alone (Metal's `prepareCompositeRun`): each
/// batch's pipeline, texture and sampler from its key, the instances packed from its entries in the
/// run's placement, and the clip data, all written into `uploads` now and bound when the pass is
/// encoded.
PreparedCompositeRun prepareCompositeRun(
    const rendering::CompositeRun &run,
    std::span<const rendering::CompositeBatch> batches,
    WGPUTextureFormat format,
    WGPUDevice device,
    CompositePipelines &pipelines,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment
);

} // namespace ipr::webgpu
