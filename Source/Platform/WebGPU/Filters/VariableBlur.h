//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/BackdropGroup.h"
#include "Rendering/VariableBlurRender.h"
#include "WebGPU/BindGroupCache.h"
#include "WebGPU/Filters/BlurPassEncoder.h"
#include "WebGPU/Filters/FilterPipelines.h"
#include <array>
#include <optional>
#include <string>
#include <unordered_map>

namespace ipr::webgpu {

/// How a chain's first level reads its input (Metal's `variableBlurCopyKernel` or
/// `variableBlurMirrorCopyKernel`).
struct VariableBlurChainSource {
    rendering::SurfaceRef input;
    InputRegionData region;
    /// When true (a backdrop group's chain), pixel indices mirror across the first and last valid
    /// texels; when false, samples outside the input frame are transparent.
    bool mirrored = false;
    std::array<float, 2> clampMin{};
    std::array<float, 2> clampMax{};
};

/// The pipelines of `Shaders/VariableBlur.wgsl`: the compute kernels that build a variable blur's or a
/// glass's chain, and the variable blur's draw.
class VariableBlurPipelines {
public:
    explicit VariableBlurPipelines(WGPUDevice device);
    VariableBlurPipelines(const VariableBlurPipelines &) = delete;
    VariableBlurPipelines &operator=(const VariableBlurPipelines &) = delete;

    /// The storage format of a chain for a destination format: `rgba8unorm` for 8-bit formats, whose
    /// `bgra8unorm` is a storage format only behind a feature, `rgba16float` for float16; undefined for
    /// any other.
    static WGPUTextureFormat chainFormat(WGPUTextureFormat format);

    /// Records the chain `layout` describes of `source` (Metal's `drawVariableBlurSurface` chain and
    /// `prepareBlurMipmap`): its first level, then each further level the 13-tap downsample of the one above,
    /// one compute pass. Its texture is pooled; the caller releases it. None (reported in `failure`) when a
    /// pipeline, the texture or upload memory is missing.
    std::optional<rendering::BackdropChain> buildChain(
        BlurContext &context,
        const VariableBlurChainSource &source,
        const rendering::VariableBlurChain &layout,
        WGPUTextureFormat destinationFormat,
        std::string &failure
    );

    /// `FilterChainBackend::drawVariableBlur` (Metal's `drawVariableBlurSurface`): the chain of the draw's
    /// input, then the draw over a new pooled surface of `width` × `height`; a cleared one for a transparent
    /// draw. Null when it cannot be recorded.
    rendering::SurfaceRef draw(
        BlurContext &context,
        const rendering::VariableBlurDraw &draw,
        size_t width,
        size_t height,
        double renderScale,
        std::string &failure
    );

    WGPUSampler linearSampler() const { return linear_.get(); }
    WGPUSampler mipmapSampler() const { return mipmap_.get(); }
    BindGroupCache &bindGroups() { return bindGroups_; }

    void prepareAsync(WGPUTextureFormat destinationFormat, PipelinePreparation &preparation);

private:
    enum class Kernel : uint32_t {
        copy,
        mirrorCopy,
        downsample,
    };

    /// A kernel's pipeline and the layout of its bind group (the storage texture's format is the layout's).
    struct KernelPipeline {
        Handle<WGPUComputePipeline, wgpuComputePipelineRelease, wgpuComputePipelineAddRef> pipeline;
        BindGroupLayoutHandle layout;
        Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> pipelineLayout;
    };

    const KernelPipeline *kernel(Kernel kernel, WGPUTextureFormat format);
    WGPURenderPipeline drawPipeline(WGPUTextureFormat format);
    WGPUShaderModule module(WGPUTextureFormat format);

    WGPUDevice device_;
    ShaderModuleHandle eightBit_;
    ShaderModuleHandle float16_;
    SamplerHandle linear_;
    SamplerHandle mipmap_;
    BindGroupLayoutHandle drawLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> drawPipelineLayout_;
    std::unordered_map<uint64_t, KernelPipeline> kernels_;
    std::unordered_map<uint64_t, RenderPipelineHandle> draws_;
    BindGroupCache bindGroups_;
};

} // namespace ipr::webgpu
