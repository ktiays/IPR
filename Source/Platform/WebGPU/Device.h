//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Diagnostics/Diagnostics.h"
#include "WebGPU/Handle.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace ipr::webgpu {

/// What the device can do, read from the adapter's features and limits when the device is created
///. Optional features the adapter has
/// are requested; a feature this table lacks is reported as a capability, never substituted.
struct DeviceCapabilities {
    /// `rgba16unorm` and `r16unorm` textures (Core's RGBA16Unorm and R16Unorm), through the standard
    /// `texture-formats-tier1` feature or Dawn's native extension. A WebGPU destination never asks
    /// for them (its intermediates are BGRA8Unorm or RGBA16Float); fields and contents may.
    bool unorm16Formats = false;
    /// `f16` in shaders; without it the shaders use float.
    bool shaderF16 = false;
    /// `bgra8unorm` as a storage texture.
    bool bgra8UnormStorage = false;
    /// Linear filtering of 32-bit float textures.
    bool float32Filterable = false;
    /// Blending onto 32-bit float render targets (`float32-blendable`).
    bool float32Blendable = false;
    uint32_t maxTextureDimension2D = 0;
    uint32_t minUniformBufferOffsetAlignment = 0;
    uint32_t minStorageBufferOffsetAlignment = 0;
    uint64_t maxUniformBufferBindingSize = 0;

    // WebGPU executes Core's general pass forms without image blocks, framebuffer fetch, or
    // memoryless attachments. Optional features such as subgroups or transient attachments are not
    // requested.
    bool supportsImageBlocks() const { return false; }
    bool supportsProgrammableBlending() const { return false; }
    bool supportsCornerMaskAttachment() const { return false; }
};

/// The WebGPU instance, adapter, device and queue a renderer executes on. Every uncaptured error
/// becomes a diagnostic (`IPR_REPORT_ERROR`) and is counted; tests fail on any. A device lost for any
/// reason but its own destruction is reported once.
///
/// Nothing here blocks. The browser is the backend's main target, and a browser's WebGPU completes
/// work on its event loop, so every asynchronous result (`DeviceRequest`, `onSubmittedWorkDone`,
/// `readTexture`) arrives in a callback inside `processEvents`, on the thread that calls it: the
/// renderer's owning thread, which in the browser is the page's (`ThreadingMode::Synchronous`). A host
/// calls `processEvents` once per turn of its loop (a `requestAnimationFrame` tick); native tests call
/// it until the result arrives.
class Device {
public:
    ~Device();
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;

    WGPUInstance instance() const { return instance_.get(); }
    WGPUAdapter adapter() const { return adapter_.get(); }
    WGPUDevice device() const { return device_.get(); }
    WGPUQueue queue() const { return queue_.get(); }
    const DeviceCapabilities &capabilities() const { return capabilities_; }
    /// The adapter's vendor, device and backend, for logs.
    const std::string &adapterDescription() const { return adapterDescription_; }

    /// Delivers the callbacks of completed work.
    void processEvents();
    /// Calls `completion` (inside `processEvents`) once the queue has finished every submission so
    /// far; its argument is whether the work succeeded.
    void onSubmittedWorkDone(std::function<void(bool)> completion);

    /// Uncaptured errors since the device was created.
    uint64_t errorCount() const { return errorCount_.load(std::memory_order_relaxed); }
    bool isLost() const { return lost_.load(std::memory_order_relaxed); }

private:
    friend class DeviceRequest;
    Device() = default;
    static void reportUncapturedError(WGPUDevice const *device, WGPUErrorType type, WGPUStringView message, void *userdata, void *);
    static void reportDeviceLost(WGPUDevice const *device, WGPUDeviceLostReason reason, WGPUStringView message, void *userdata, void *);
    void readCapabilities();

    InstanceHandle instance_;
    AdapterHandle adapter_;
    DeviceHandle device_;
    QueueHandle queue_;
    DeviceCapabilities capabilities_;
    std::string adapterDescription_;
    std::atomic<uint64_t> errorCount_{0};
    std::atomic<bool> lost_{false};
    bool destroying_ = false;
    DiagnosticGate errorGate_;
};

/// A request for a device on the default adapter, in flight until its completion runs inside
/// `processEvents` with the device, or with null (reported) when there is no adapter or device.
class DeviceRequest {
public:
    using Completion = std::function<void(std::unique_ptr<Device> device)>;

    /// Starts a request; null (reported) when no WebGPU instance can be created.
    static std::shared_ptr<DeviceRequest> start(Completion completion);
    ~DeviceRequest();
    DeviceRequest(const DeviceRequest &) = delete;
    DeviceRequest &operator=(const DeviceRequest &) = delete;

    /// Delivers the request's callbacks; the completion runs in one of these calls.
    void processEvents();
    bool isFinished() const { return finished_; }

private:
    DeviceRequest() = default;
    void requestDevice(WGPUAdapter adapter);
    void finish(bool succeeded);

    InstanceHandle instance_;
    std::unique_ptr<Device> device_;
    Completion completion_;
    bool finished_ = false;
};

/// A string from a `webgpu.h` string view.
std::string string(WGPUStringView view);

} // namespace ipr::webgpu
