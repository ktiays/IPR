//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/CornerMask/CornerMaskDraw.h"
#include "WebGPU/BindGroupCache.h"
#include "WebGPU/FrameEncoder.h"
#include "WebGPU/Handle.h"
#include "WebGPU/PipelinePreparation.h"
#include "WebGPU/UploadArena.h"
#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ipr::webgpu {

/// The parameters of the restore in `Shaders/CornerMask.wgsl` (Metal's `shader::CornerMaskParameters`
/// with the projection), in WGSL's storage layout.
struct CornerMaskParameters {
    std::array<float, 4> projection{};
    std::array<float, 2> blend{};
    uint32_t continuous = 0;
    uint32_t clampsCoordinates = 0;
};
static_assert(sizeof(CornerMaskParameters) == 32, "WGSL's storage layout of CornerMaskParameters");

/// A rounded-clip container's corner mask on the packed route, the general form for a backend without
/// programmable blending (`CornerMaskRestore::twoDraw`): the save pass and the two-draw restore of
/// `Shaders/CornerMask.wgsl` (Metal's `saveCornerRegions` and `drawCornerMaskRestore`).
class CornerMaskPipelines {
public:
    explicit CornerMaskPipelines(WGPUDevice device);
    CornerMaskPipelines(const CornerMaskPipelines &) = delete;
    CornerMaskPipelines &operator=(const CornerMaskPipelines &) = delete;

    /// Whether the save and both restore pipelines exist for `format`.
    bool hasPipelines(WGPUTextureFormat format);
    void prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation);
    /// Records the save: `saved` cleared, then each region's part of it taking the `destination` texels
    /// it covers. False (nothing recorded) without pipelines or upload memory.
    bool recordSave(
        FrameEncoder &encoder,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        const rendering::SurfaceRef &destination,
        const rendering::SurfaceRef &saved,
        const std::vector<rendering::CornerMaskSave> &saves
    );
    /// Records the two-draw restore into the open draw operation `operation` on the destination.
    bool recordRestore(
        FrameEncoder &encoder,
        size_t operation,
        UploadArena &uploads,
        uint32_t storageOffsetAlignment,
        const rendering::CornerMaskDraw &draw,
        const rendering::SurfaceRef &saved,
        WGPUTextureFormat format
    );
    BindGroupCache &bindGroups() { return bindGroups_; }

private:
    enum class Kind : uint32_t {
        save,
        multiply,
        add,
    };
    WGPURenderPipeline pipeline(Kind kind, WGPUTextureFormat format);

    WGPUDevice device_;
    ShaderModuleHandle shader_;
    BindGroupLayoutHandle saveLayout_;
    BindGroupLayoutHandle restoreLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> savePipelineLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> restorePipelineLayout_;
    std::unordered_map<uint64_t, RenderPipelineHandle> pipelines_;
    BindGroupCache bindGroups_;
};

} // namespace ipr::webgpu
