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
#include "WebGPU/Texture.h"
#include "WebGPU/UploadArena.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace ipr::webgpu {

/// What a blur, a variable blur or a glass executes in: the frame's encoder and uploads, the frame's pool
/// for its levels, chains and outputs, and the renderer's surface table.
struct BlurContext {
    FrameEncoder &encoder;
    UploadArena &uploads;
    const DeviceCapabilities &capabilities;
    /// A pooled surface of at least this size, format and usage; null when none can be acquired.
    std::function<rendering::SurfaceRef(size_t width, size_t height, WGPUTextureFormat format, TextureUsage usage)> acquire;
    /// A pooled surface of exactly this size with a full mipmap chain.
    std::function<rendering::SurfaceRef(size_t width, size_t height, WGPUTextureFormat format, TextureUsage usage)> acquireMipmapped;
    std::function<void(const rendering::SurfaceRef &surface)> release;
    /// The surface of a texture that is not pooled (a view of a chain's levels).
    std::function<rendering::SurfaceRef(const std::shared_ptr<Texture> &texture)> surface;
};

/// Render pipelines of `Shaders/Blur.wgsl`: render-form blur passes, upsampling, and blur source
/// preparation.
class BlurPipelines {
public:
    explicit BlurPipelines(WGPUDevice device);
    BlurPipelines(const BlurPipelines &) = delete;
    BlurPipelines &operator=(const BlurPipelines &) = delete;

    WGPURenderPipeline pipeline(const char *fragment, WGPUTextureFormat format, bool sourceOver = false);
    /// The source preparation's pipeline into `format`.
    WGPURenderPipeline sourcePipeline(WGPUTextureFormat format);
    void prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation);

    WGPUBindGroupLayout passLayout() const { return passLayout_.get(); }
    WGPUBindGroupLayout sourceLayout() const { return sourceLayout_.get(); }
    WGPUSampler linearSampler() const { return linear_.get(); }
    WGPUSampler nearestSampler() const { return nearest_.get(); }
    WGPUDevice device() const { return device_; }
    BindGroupCache &bindGroups() { return bindGroups_; }

private:
    WGPUDevice device_;
    ShaderModuleHandle shader_;
    SamplerHandle linear_;
    SamplerHandle nearest_;
    BindGroupLayoutHandle passLayout_;
    BindGroupLayoutHandle sourceLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> passPipelineLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> sourcePipelineLayout_;
    std::unordered_map<std::string, RenderPipelineHandle> pipelines_;
    BindGroupCache bindGroups_;
};

/// `FilterChainBackend::prepareBlurSource` (Metal's `prepareBlurSourceWithoutImageBlocks`): `input`'s pixels
/// over `bounds` (on the target's grid, `anchor` its pixel grid anchor) drawn into a new pooled surface of
/// `format` whose texel (0, 0) is `bounds`' origin, transparent everywhere else, `kBlurSourceMargin` texels
/// larger than `bounds` on each far side. One render pass writes every texel; Metal's compute copy would
/// need a storage-writable 8-bit format, which WebGPU offers only behind a feature. Null when it cannot be
/// recorded.
rendering::SurfaceRef prepareBlurSource(
    BlurPipelines &pipelines,
    BlurContext &context,
    const rendering::RenderContent &input,
    const rendering::PixelBounds &bounds,
    double renderScale,
    std::array<int32_t, 2> anchor,
    WGPUTextureFormat format
);

/// `FilterChainBackend::drawBlur` (Metal's `drawBlurSurface`): Core's pass sequence executed pass by pass
/// in the render form into a new pooled surface of the destination's size and format. Null, with
/// `failure` set, when a resource is missing or a pass is not executable; nothing is recorded then.
rendering::SurfaceRef drawBlur(BlurPipelines &pipelines, BlurContext &context, const rendering::BlurDraw &blur, std::string &failure);

struct BatchedBlurStageItem {
    const rendering::BlurPass *pass = nullptr;
    std::array<uint32_t, 2> readOrigin{};
    std::array<uint32_t, 4> writeViewport{};
};

/// Executes one render-form blur stage across a batch of independent cards packed into `readSurface`
/// and writing into their placed slots in cleared `writeSurface` in one render pass.
bool encodeBlurBatchStage(
    BlurPipelines &pipelines,
    BlurContext &context,
    const rendering::SurfaceRef &readSurface,
    const rendering::SurfaceRef &writeSurface,
    std::span<const BatchedBlurStageItem> items,
    std::string &failure
);

} // namespace ipr::webgpu
