//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SDFDraw.h"
#include "WebGPU/BindGroupCache.h"
#include "WebGPU/Filters/BlurPassEncoder.h"
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace ipr::webgpu {

/// One effect operation's draw: its fragment's index (glass displacement, key-fill highlight, diffuse key-fill
/// highlight, visualization) and its uniforms in WGSL's storage layout, the field read first.
struct SDFEffectOperationData {
    uint32_t kind = 0;
    std::vector<uint8_t> uniforms;
};

/// Core's effect draws in the effect fragments' layout (Metal's `encodeSDFEffectDraws`).
std::vector<SDFEffectOperationData> sdfEffectOperations(const rendering::SDFEffectDraws &draws);

/// The SDF field draws and the full-screen effects (`Shaders/SDFField.wgsl`; Metal's `SDF/SDFFieldPass`).
class SDFFieldPipelines {
public:
    explicit SDFFieldPipelines(WGPUDevice device);
    SDFFieldPipelines(const SDFFieldPipelines &) = delete;
    SDFFieldPipelines &operator=(const SDFFieldPipelines &) = delete;

    /// `RasterExecution::drawSDFField` (Metal's `drawSDFField`): the target cleared, then each element in
    /// drawing order within the field's scissor, its corner cells then its box cells. A union or a
    /// subtraction reads the field drawn before it from a copy, made after ending the pass and before
    /// reopening it, loading: Metal's route without programmable blending (its simulator build). False,
    /// with `failure` set, when a resource is missing.
    bool drawField(BlurContext &context, const rendering::SDFFieldDraw &draw, const rendering::SurfaceRef &target, std::string &failure);

    /// `RasterExecution::drawSDFEffect` (Metal's `drawSDFEffect`): every operation drawn full-screen over a
    /// cleared surface of `width` × `height` in `draws.format`, within `scissor`, blending source-over when
    /// `draws.blends`. `placeholder` is bound for an inlined field, which has no surface. Null, with
    /// `failure` set, when a resource is missing.
    rendering::SurfaceRef drawEffect(
        BlurContext &context,
        const rendering::SDFEffectDraws &draws,
        const rendering::RenderContent &field,
        const std::array<uint32_t, 4> &scissor,
        size_t width,
        size_t height,
        WGPUTextureView placeholder,
        std::string &failure
    );

    void prepareAsync(WGPUTextureFormat intermediateFormat, PipelinePreparation &preparation);
    BindGroupCache &bindGroups() { return bindGroups_; }

private:
    enum class ElementFragment : uint32_t {
        write,
        unionTexture,
        subtractionTexture,
    };

    WGPURenderPipeline elementPipeline(ElementFragment fragment);
    WGPURenderPipeline effectPipeline(uint32_t kind, WGPUTextureFormat format, bool blends);

    WGPUDevice device_;
    ShaderModuleHandle shader_;
    SamplerHandle nearest_;
    BindGroupLayoutHandle writeLayout_;
    BindGroupLayoutHandle readLayout_;
    std::array<BindGroupLayoutHandle, 4> effectLayouts_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> writePipelineLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> readPipelineLayout_;
    std::array<Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef>, 4> effectPipelineLayouts_;
    std::unordered_map<uint64_t, RenderPipelineHandle> pipelines_;
    BindGroupCache bindGroups_;
};

} // namespace ipr::webgpu
