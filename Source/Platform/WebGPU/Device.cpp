//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/Device.h"
#include <vector>

namespace ipr::webgpu {

namespace {

constexpr const char *kCategory = "WebGPU";

const char *errorTypeName(WGPUErrorType type) {
    switch (type) {
        case WGPUErrorType_Validation:
            return "validation";
        case WGPUErrorType_OutOfMemory:
            return "out of memory";
        case WGPUErrorType_Internal:
            return "internal";
        default:
            return "unknown";
    }
}

const char *backendName(WGPUBackendType type) {
    switch (type) {
        case WGPUBackendType_Metal:
            return "Metal";
        case WGPUBackendType_Vulkan:
            return "Vulkan";
        case WGPUBackendType_D3D12:
            return "D3D12";
        case WGPUBackendType_D3D11:
            return "D3D11";
        case WGPUBackendType_OpenGL:
            return "OpenGL";
        case WGPUBackendType_OpenGLES:
            return "OpenGLES";
        case WGPUBackendType_WebGPU:
            return "WebGPU";
        case WGPUBackendType_Null:
            return "Null";
        default:
            return "unknown";
    }
}

} // namespace

std::string string(WGPUStringView view) {
    if (!view.data) {
        return {};
    }
    if (view.length == WGPU_STRLEN) {
        return std::string(view.data);
    }
    return std::string(view.data, view.length);
}

std::shared_ptr<DeviceRequest> DeviceRequest::start(Completion completion) {
    std::shared_ptr<DeviceRequest> request(new DeviceRequest());
    request->completion_ = std::move(completion);
    request->instance_ = InstanceHandle(wgpuCreateInstance(nullptr));
    if (!request->instance_) {
        IPR_REPORT_ERROR(kCategory, "could not create a WebGPU instance");
        return nullptr;
    }
    request->device_.reset(new Device());
    request->device_->instance_ = InstanceHandle::retain(request->instance_.get());

    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.featureLevel = WGPUFeatureLevel_Core;
    options.powerPreference = WGPUPowerPreference_HighPerformance;
    WGPURequestAdapterCallbackInfo callback = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_AllowProcessEvents;
    callback.callback = [](WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void *userdata, void *) {
        auto *request = static_cast<DeviceRequest *>(userdata);
        if (status == WGPURequestAdapterStatus_CallbackCancelled || request->finished_) {
            return;
        }
        if (status != WGPURequestAdapterStatus_Success || !adapter) {
            IPR_REPORT_ERROR(kCategory, "no WebGPU adapter: ", string(message));
            request->finish(false);
            return;
        }
        request->requestDevice(adapter);
    };
    callback.userdata1 = request.get();
    wgpuInstanceRequestAdapter(request->instance_.get(), &options, callback);
    return request;
}

DeviceRequest::~DeviceRequest() {
    // Releasing the instance cancels callbacks still pending; they must not finish the request.
    finished_ = true;
    completion_ = nullptr;
    device_.reset();
    instance_.reset();
}

void DeviceRequest::processEvents() {
    if (instance_) {
        wgpuInstanceProcessEvents(instance_.get());
    }
}

void DeviceRequest::requestDevice(WGPUAdapter adapter) {
    Device &device = *device_;
    device.adapter_ = AdapterHandle(adapter);
    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
        device.adapterDescription_ = string(info.vendor) + " " + string(info.device) + " (" + backendName(info.backendType) + ")";
        wgpuAdapterInfoFreeMembers(info);
    }

    // Request every optional feature the backend uses that the adapter has.
    DeviceCapabilities &capabilities = device.capabilities_;
    std::vector<WGPUFeatureName> features;
    const auto request = [&](WGPUFeatureName feature, bool &capability) {
        capability = wgpuAdapterHasFeature(adapter, feature);
        if (capability) {
            features.push_back(feature);
        }
    };
    // The 16-bit normalized formats: the standard `texture-formats-tier1` (browsers), else Dawn's own
    // extension (native Dawn on adapters without the tier).
    request(WGPUFeatureName_TextureFormatsTier1, capabilities.unorm16Formats);
    if (!capabilities.unorm16Formats) {
        request(WGPUFeatureName_Unorm16TextureFormats, capabilities.unorm16Formats);
    }
    request(WGPUFeatureName_ShaderF16, capabilities.shaderF16);
    request(WGPUFeatureName_BGRA8UnormStorage, capabilities.bgra8UnormStorage);
    request(WGPUFeatureName_Float32Filterable, capabilities.float32Filterable);
    request(WGPUFeatureName_Float32Blendable, capabilities.float32Blendable);

    // The default limits cap 2D textures at 8192; a drawable or an atlas may need the adapter's.
    WGPULimits adapterLimits = WGPU_LIMITS_INIT;
    WGPULimits requiredLimits = WGPU_LIMITS_INIT;
    if (wgpuAdapterGetLimits(adapter, &adapterLimits) == WGPUStatus_Success) {
        requiredLimits.maxTextureDimension2D = adapterLimits.maxTextureDimension2D;
    }

    WGPUDeviceDescriptor descriptor = WGPU_DEVICE_DESCRIPTOR_INIT;
    descriptor.label = stringView("IPR");
    descriptor.requiredFeatureCount = features.size();
    descriptor.requiredFeatures = features.data();
    descriptor.requiredLimits = &requiredLimits;
    descriptor.uncapturedErrorCallbackInfo.callback = &Device::reportUncapturedError;
    descriptor.uncapturedErrorCallbackInfo.userdata1 = &device;
    descriptor.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    descriptor.deviceLostCallbackInfo.callback = &Device::reportDeviceLost;
    descriptor.deviceLostCallbackInfo.userdata1 = &device;
    WGPURequestDeviceCallbackInfo callback = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_AllowProcessEvents;
    callback.callback = [](WGPURequestDeviceStatus status, WGPUDevice created, WGPUStringView message, void *userdata, void *) {
        auto *request = static_cast<DeviceRequest *>(userdata);
        if (status == WGPURequestDeviceStatus_CallbackCancelled || request->finished_) {
            if (created) {
                wgpuDeviceRelease(created);
            }
            return;
        }
        if (status != WGPURequestDeviceStatus_Success || !created) {
            IPR_REPORT_ERROR(kCategory, "could not create a WebGPU device on ", request->device_->adapterDescription_, ": ", string(message));
            request->finish(false);
            return;
        }
        request->device_->device_ = DeviceHandle(created);
        request->device_->queue_ = QueueHandle(wgpuDeviceGetQueue(created));
        request->device_->readCapabilities();
        request->finish(true);
    };
    callback.userdata1 = this;
    wgpuAdapterRequestDevice(adapter, &descriptor, callback);
}

void DeviceRequest::finish(bool succeeded) {
    finished_ = true;
    Completion completion = std::move(completion_);
    completion_ = nullptr;
    std::unique_ptr<Device> device = succeeded ? std::move(device_) : nullptr;
    device_.reset();
    if (completion) {
        completion(std::move(device));
    }
}

void Device::readCapabilities() {
    WGPULimits limits = WGPU_LIMITS_INIT;
    if (wgpuDeviceGetLimits(device_.get(), &limits) == WGPUStatus_Success) {
        capabilities_.maxTextureDimension2D = limits.maxTextureDimension2D;
        capabilities_.minUniformBufferOffsetAlignment = limits.minUniformBufferOffsetAlignment;
        capabilities_.minStorageBufferOffsetAlignment = limits.minStorageBufferOffsetAlignment;
        capabilities_.maxUniformBufferBindingSize = limits.maxUniformBufferBindingSize;
    }
}

Device::~Device() {
    // Releasing the last device reference destroys it, and the lost callback reports `Destroyed`.
    destroying_ = true;
    queue_.reset();
    device_.reset();
    if (instance_) {
        wgpuInstanceProcessEvents(instance_.get());
    }
}

void Device::processEvents() {
    wgpuInstanceProcessEvents(instance_.get());
}

void Device::onSubmittedWorkDone(std::function<void(bool)> completion) {
    auto *pending = new std::function<void(bool)>(std::move(completion));
    WGPUQueueWorkDoneCallbackInfo callback = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_AllowProcessEvents;
    callback.callback = [](WGPUQueueWorkDoneStatus status, WGPUStringView, void *userdata, void *) {
        std::unique_ptr<std::function<void(bool)>> completion(static_cast<std::function<void(bool)> *>(userdata));
        if (*completion) {
            (*completion)(status == WGPUQueueWorkDoneStatus_Success);
        }
    };
    callback.userdata1 = pending;
    wgpuQueueOnSubmittedWorkDone(queue_.get(), callback);
}

void Device::reportUncapturedError(WGPUDevice const *, WGPUErrorType type, WGPUStringView message, void *userdata, void *) {
    auto *device = static_cast<Device *>(userdata);
    device->errorCount_.fetch_add(1, std::memory_order_relaxed);
    device->errorGate_.report(
        DiagnosticLevel::Error,
        kCategory,
        diagnostics::message("WebGPU ", errorTypeName(type), " error: ", string(message))
    );
}

void Device::reportDeviceLost(WGPUDevice const *, WGPUDeviceLostReason reason, WGPUStringView message, void *userdata, void *) {
    auto *device = static_cast<Device *>(userdata);
    device->lost_.store(true, std::memory_order_relaxed);
    if (device->destroying_ || reason == WGPUDeviceLostReason_Destroyed || reason == WGPUDeviceLostReason_CallbackCancelled) {
        return;
    }
    IPR_REPORT_ERROR(kCategory, "the WebGPU device was lost (reason ", static_cast<int>(reason), "): ", string(message));
}

} // namespace ipr::webgpu
