//
//  Created by ktiays on 2026/11/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGPU/Handle.h"
#include <cstddef>
#include <functional>
#include <memory>

namespace ipr::webgpu {

/// Coordinates asynchronous creation of render and compute pipelines (`wgpuDeviceCreateRenderPipelineAsync`
/// and `wgpuDeviceCreateComputePipelineAsync`) so shader modules and driver pipeline states compile off the
/// owning thread ahead of the first frame.
class PipelinePreparation {
public:
    using Completion = std::function<void(bool succeeded)>;

    explicit PipelinePreparation(WGPUDevice device, std::shared_ptr<const bool> alive = nullptr);
    PipelinePreparation(const PipelinePreparation &) = delete;
    PipelinePreparation &operator=(const PipelinePreparation &) = delete;

    WGPUDevice device() const {
        return device_;
    }

    /// Records a failure discovered before `finish` (such as a missing shader module or pipeline layout).
    void noteFailure();

    /// Starts asynchronous creation of `descriptor` and calls `store` on the owning thread
    /// (`Device::processEvents`) when creation succeeds while `*alive` holds.
    void createRenderPipeline(
        const WGPURenderPipelineDescriptor &descriptor,
        std::function<void(RenderPipelineHandle)> store
    );

    /// Starts asynchronous creation of `descriptor` and calls `store` on the owning thread
    /// (`Device::processEvents`) when creation succeeds while `*alive` holds.
    void createComputePipeline(
        const WGPUComputePipelineDescriptor &descriptor,
        std::function<void(ComputePipelineHandle)> store
    );

    /// Delivers `completion` once every pipeline queued on this preparation has settled (immediately when
    /// none remain in flight).
    void finish(Completion completion);

private:
    struct State {
        std::shared_ptr<const bool> alive;
        size_t pending = 1;
        bool succeeded = true;
        bool finished = false;
        Completion completion;

        void completeOne(bool ok);
    };

    WGPUDevice device_ = nullptr;
    std::shared_ptr<State> state_;
};

} // namespace ipr::webgpu
