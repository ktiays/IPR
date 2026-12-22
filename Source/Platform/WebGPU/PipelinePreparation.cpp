//
//  Created by ktiays on 2026/11/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/PipelinePreparation.h"
#include "Diagnostics/Diagnostics.h"
#include "WebGPU/Device.h"
#include <utility>

namespace ipr::webgpu {

namespace {

constexpr const char *kCategory = "WebGPU";

} // namespace

PipelinePreparation::PipelinePreparation(WGPUDevice device, std::shared_ptr<const bool> alive) : device_(device) {
    state_ = std::make_shared<State>();
    if (alive) {
        state_->alive = std::move(alive);
    } else {
        state_->alive = std::make_shared<const bool>(true);
    }
    if (!device_) {
        state_->succeeded = false;
    }
}

void PipelinePreparation::State::completeOne(bool ok) {
    if (!ok) {
        succeeded = false;
    }
    if (pending == 0) {
        return;
    }
    --pending;
    if (pending == 0 && completion) {
        Completion callback = std::move(completion);
        if (!alive || *alive) {
            callback(succeeded);
        }
    }
}

void PipelinePreparation::noteFailure() {
    state_->succeeded = false;
}

void PipelinePreparation::createRenderPipeline(
    const WGPURenderPipelineDescriptor &descriptor,
    std::function<void(RenderPipelineHandle)> store
) {
    if (!device_ || state_->finished) {
        state_->succeeded = false;
        return;
    }
    struct Request {
        std::shared_ptr<State> state;
        std::function<void(RenderPipelineHandle)> store;
    };
    ++state_->pending;
    auto request = std::make_unique<Request>(Request{state_, std::move(store)});
    WGPUCreateRenderPipelineAsyncCallbackInfo callback = WGPU_CREATE_RENDER_PIPELINE_ASYNC_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_AllowProcessEvents;
    callback.callback = [](
        WGPUCreatePipelineAsyncStatus status,
        WGPURenderPipeline pipeline,
        WGPUStringView message,
        void *userdata1,
        void *
    ) {
        std::unique_ptr<Request> owned(static_cast<Request *>(userdata1));
        RenderPipelineHandle handle(pipeline);
        const bool ownerAlive = !owned->state->alive || *owned->state->alive;
        if (status == WGPUCreatePipelineAsyncStatus_CallbackCancelled || !ownerAlive) {
            owned->state->completeOne(false);
            return;
        }
        if (status != WGPUCreatePipelineAsyncStatus_Success || !handle) {
            IPR_REPORT_ERROR(kCategory, "asynchronous render pipeline creation failed: ", string(message));
            owned->state->completeOne(false);
            return;
        }
        if (owned->store) {
            owned->store(std::move(handle));
        }
        owned->state->completeOne(true);
    };
    callback.userdata1 = request.release();
    wgpuDeviceCreateRenderPipelineAsync(device_, &descriptor, callback);
}

void PipelinePreparation::createComputePipeline(
    const WGPUComputePipelineDescriptor &descriptor,
    std::function<void(ComputePipelineHandle)> store
) {
    if (!device_ || state_->finished) {
        state_->succeeded = false;
        return;
    }
    struct Request {
        std::shared_ptr<State> state;
        std::function<void(ComputePipelineHandle)> store;
    };
    ++state_->pending;
    auto request = std::make_unique<Request>(Request{state_, std::move(store)});
    WGPUCreateComputePipelineAsyncCallbackInfo callback = WGPU_CREATE_COMPUTE_PIPELINE_ASYNC_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_AllowProcessEvents;
    callback.callback = [](
        WGPUCreatePipelineAsyncStatus status,
        WGPUComputePipeline pipeline,
        WGPUStringView message,
        void *userdata1,
        void *
    ) {
        std::unique_ptr<Request> owned(static_cast<Request *>(userdata1));
        ComputePipelineHandle handle(pipeline);
        const bool ownerAlive = !owned->state->alive || *owned->state->alive;
        if (status == WGPUCreatePipelineAsyncStatus_CallbackCancelled || !ownerAlive) {
            owned->state->completeOne(false);
            return;
        }
        if (status != WGPUCreatePipelineAsyncStatus_Success || !handle) {
            IPR_REPORT_ERROR(kCategory, "asynchronous compute pipeline creation failed: ", string(message));
            owned->state->completeOne(false);
            return;
        }
        if (owned->store) {
            owned->store(std::move(handle));
        }
        owned->state->completeOne(true);
    };
    callback.userdata1 = request.release();
    wgpuDeviceCreateComputePipelineAsync(device_, &descriptor, callback);
}

void PipelinePreparation::finish(Completion completion) {
    if (state_->finished) {
        return;
    }
    state_->finished = true;
    state_->completion = std::move(completion);
    state_->completeOne(true);
}

} // namespace ipr::webgpu
