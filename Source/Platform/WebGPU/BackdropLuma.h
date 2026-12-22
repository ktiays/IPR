//
//  Created by ktiays on 2026/11/15.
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
#include <functional>
#include <memory>
#include <vector>

namespace ipr::webgpu {

/// One recorded backdrop luma readback awaiting submission or cleanup.
struct PendingBackdropLumaMeasurement {
    uint64_t id = 0;
    BufferHandle resultBuffer;
    BufferHandle readbackBuffer;
    std::function<void(float)> completion;
};

/// Two-pass compute reduction of a captured backdrop surface's average luminance.
class BackdropLumaPipelines {
public:
    explicit BackdropLumaPipelines(WGPUDevice device);
    BackdropLumaPipelines(const BackdropLumaPipelines &) = delete;
    BackdropLumaPipelines &operator=(const BackdropLumaPipelines &) = delete;

    /// Records the two compute passes and a 16-byte buffer copy into a mappable readback buffer, appending
    /// the pending readback to `pending`.
    void record(
        FrameEncoder &encoder,
        UploadArena &uploads,
        UploadArena &scratch,
        uint32_t storageOffsetAlignment,
        const rendering::SurfaceRef &surface,
        const rendering::PixelBounds &region,
        std::function<void(float)> completion,
        std::vector<PendingBackdropLumaMeasurement> &pending
    );

    /// Maps every buffer in `pending` after `wgpuQueueSubmit` and delivers its raw Rec.709 luminance.
    void submitPending(std::vector<PendingBackdropLumaMeasurement> &pending);

    /// Returns unsubmitted buffers in `pending` back to the pool.
    void discardPending(std::vector<PendingBackdropLumaMeasurement> &pending);

    /// Whether a submitted `wgpuBufferMapAsync` readback has not yet delivered its callback.
    bool hasPendingMeasurements() const { return readbackPool_->inFlight > 0; }

    void prepareAsync(PipelinePreparation &preparation);
    BindGroupCache &bindGroups() { return bindGroups_; }

private:
    struct BufferPair {
        uint64_t id = 0;
        BufferHandle resultBuffer;
        BufferHandle readbackBuffer;
    };

    struct ReadbackPool {
        std::vector<BufferPair> pairs;
        size_t inFlight = 0;
        void recycle(BufferPair pair) {
            if (pair.resultBuffer && pair.readbackBuffer) {
                pairs.push_back(std::move(pair));
            }
        }
    };

    BufferPair acquireBufferPair();
    WGPUComputePipeline averagePipeline();
    WGPUComputePipeline sumPipeline();

    WGPUDevice device_;
    ShaderModuleHandle shader_;
    BindGroupLayoutHandle averageLayout_;
    BindGroupLayoutHandle sumLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> averagePipelineLayout_;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> sumPipelineLayout_;
    Handle<WGPUComputePipeline, wgpuComputePipelineRelease, wgpuComputePipelineAddRef> averagePipeline_;
    Handle<WGPUComputePipeline, wgpuComputePipelineRelease, wgpuComputePipelineAddRef> sumPipeline_;
    std::shared_ptr<ReadbackPool> readbackPool_ = std::make_shared<ReadbackPool>();
    BindGroupCache bindGroups_;
};

} // namespace ipr::webgpu
