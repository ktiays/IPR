//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <webgpu/webgpu.h>
#include <utility>

namespace ipr::webgpu {

/// Owns one reference to a `webgpu.h` object and releases it with `Release`. Moving transfers the
/// reference; `retain` takes an additional one on an object someone else owns.
template <typename Object, void (*Release)(Object), void (*AddRef)(Object)>
class Handle {
public:
    Handle() = default;
    /// Takes ownership of the reference `object` carries (what a `wgpu*Create*` call returns).
    explicit Handle(Object object) : object_(object) {}
    ~Handle() { reset(); }

    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;

    Handle(Handle &&other) noexcept : object_(std::exchange(other.object_, nullptr)) {}

    Handle &operator=(Handle &&other) noexcept {
        if (this != &other) {
            reset();
            object_ = std::exchange(other.object_, nullptr);
        }
        return *this;
    }

    /// A handle that adds a reference to `object`, which its caller keeps.
    static Handle retain(Object object) {
        if (object) {
            AddRef(object);
        }
        return Handle(object);
    }

    Object get() const { return object_; }

    explicit operator bool() const { return object_ != nullptr; }

    void reset() {
        if (object_) {
            Release(object_);
            object_ = nullptr;
        }
    }

private:
    Object object_ = nullptr;
};

using InstanceHandle = Handle<WGPUInstance, wgpuInstanceRelease, wgpuInstanceAddRef>;
using AdapterHandle = Handle<WGPUAdapter, wgpuAdapterRelease, wgpuAdapterAddRef>;
using DeviceHandle = Handle<WGPUDevice, wgpuDeviceRelease, wgpuDeviceAddRef>;
using QueueHandle = Handle<WGPUQueue, wgpuQueueRelease, wgpuQueueAddRef>;
using TextureHandle = Handle<WGPUTexture, wgpuTextureRelease, wgpuTextureAddRef>;
using TextureViewHandle = Handle<WGPUTextureView, wgpuTextureViewRelease, wgpuTextureViewAddRef>;
using BufferHandle = Handle<WGPUBuffer, wgpuBufferRelease, wgpuBufferAddRef>;
using SamplerHandle = Handle<WGPUSampler, wgpuSamplerRelease, wgpuSamplerAddRef>;
using ShaderModuleHandle = Handle<WGPUShaderModule, wgpuShaderModuleRelease, wgpuShaderModuleAddRef>;
using RenderPipelineHandle = Handle<WGPURenderPipeline, wgpuRenderPipelineRelease, wgpuRenderPipelineAddRef>;
using ComputePipelineHandle = Handle<WGPUComputePipeline, wgpuComputePipelineRelease, wgpuComputePipelineAddRef>;
using BindGroupLayoutHandle = Handle<WGPUBindGroupLayout, wgpuBindGroupLayoutRelease, wgpuBindGroupLayoutAddRef>;
using PipelineLayoutHandle = Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef>;
using BindGroupHandle = Handle<WGPUBindGroup, wgpuBindGroupRelease, wgpuBindGroupAddRef>;
using CommandEncoderHandle = Handle<WGPUCommandEncoder, wgpuCommandEncoderRelease, wgpuCommandEncoderAddRef>;
using CommandBufferHandle = Handle<WGPUCommandBuffer, wgpuCommandBufferRelease, wgpuCommandBufferAddRef>;

/// A string view over a C string literal or a null-terminated string.
inline WGPUStringView stringView(const char *text) {
    return WGPUStringView{text, WGPU_STRLEN};
}

} // namespace ipr::webgpu
