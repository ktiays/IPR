//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/PixelFormat.h"

namespace ipr::webgpu {

WGPUTextureFormat textureFormat(PixelFormat format, const DeviceCapabilities &capabilities) {
    switch (format) {
        case PixelFormat::BGRA8Unorm:
            return WGPUTextureFormat_BGRA8Unorm;
        case PixelFormat::R16Unorm:
            return capabilities.unorm16Formats ? WGPUTextureFormat_R16Unorm : WGPUTextureFormat_Undefined;
        case PixelFormat::R32Float:
            return WGPUTextureFormat_R32Float;
        case PixelFormat::RGBA16Unorm:
            return capabilities.unorm16Formats ? WGPUTextureFormat_RGBA16Unorm : WGPUTextureFormat_Undefined;
        case PixelFormat::RGBA16Float:
            return WGPUTextureFormat_RGBA16Float;
        case PixelFormat::RGBA32Float:
            return WGPUTextureFormat_RGBA32Float;
        case PixelFormat::RGB10A2Unorm:
            return WGPUTextureFormat_RGB10A2Unorm;
        case PixelFormat::RG16Float:
            return WGPUTextureFormat_RG16Float;
        case PixelFormat::Invalid:
            return WGPUTextureFormat_Undefined;
    }
    return WGPUTextureFormat_Undefined;
}

PixelFormat corePixelFormat(WGPUTextureFormat format) {
    switch (format) {
        case WGPUTextureFormat_BGRA8Unorm:
            return PixelFormat::BGRA8Unorm;
        case WGPUTextureFormat_R16Unorm:
            return PixelFormat::R16Unorm;
        case WGPUTextureFormat_R32Float:
            return PixelFormat::R32Float;
        case WGPUTextureFormat_RGBA16Unorm:
            return PixelFormat::RGBA16Unorm;
        case WGPUTextureFormat_RGBA16Float:
            return PixelFormat::RGBA16Float;
        case WGPUTextureFormat_RGBA32Float:
            return PixelFormat::RGBA32Float;
        case WGPUTextureFormat_RGB10A2Unorm:
            return PixelFormat::RGB10A2Unorm;
        case WGPUTextureFormat_RG16Float:
            return PixelFormat::RG16Float;
        default:
            return PixelFormat::Invalid;
    }
}

DestinationPrecision destinationPrecision(WGPUTextureFormat format) {
    switch (format) {
        case WGPUTextureFormat_BGRA8Unorm:
        case WGPUTextureFormat_BGRA8UnormSrgb:
        case WGPUTextureFormat_RGBA8Unorm:
        case WGPUTextureFormat_RGBA8UnormSrgb:
            return DestinationPrecision::Unorm8;
        case WGPUTextureFormat_RGBA16Unorm:
            return DestinationPrecision::Unorm16;
        case WGPUTextureFormat_RGBA16Float:
            return DestinationPrecision::Float16;
        case WGPUTextureFormat_RGBA32Float:
            return DestinationPrecision::Float32;
        default:
            return DestinationPrecision::Unknown;
    }
}

uint32_t bytesPerTexel(WGPUTextureFormat format) {
    switch (format) {
        case WGPUTextureFormat_R8Unorm:
            return 1;
        case WGPUTextureFormat_BGRA8Unorm:
        case WGPUTextureFormat_BGRA8UnormSrgb:
        case WGPUTextureFormat_RGBA8Unorm:
        case WGPUTextureFormat_RGBA8UnormSrgb:
        case WGPUTextureFormat_R32Float:
        case WGPUTextureFormat_RGB10A2Unorm:
        case WGPUTextureFormat_RG16Float:
            return 4;
        case WGPUTextureFormat_R16Unorm:
            return 2;
        case WGPUTextureFormat_RGBA16Unorm:
        case WGPUTextureFormat_RGBA16Float:
            return 8;
        case WGPUTextureFormat_RGBA32Float:
            return 16;
        default:
            return 0;
    }
}

bool supportsStorage(WGPUTextureFormat format, const DeviceCapabilities &capabilities) {
    switch (format) {
        case WGPUTextureFormat_BGRA8Unorm:
            return capabilities.bgra8UnormStorage;
        case WGPUTextureFormat_RGBA8Unorm:
        case WGPUTextureFormat_R32Float:
        case WGPUTextureFormat_RGBA16Float:
        case WGPUTextureFormat_RGBA32Float:
            return true;
        default:
            // The 16-bit normalized formats are not storage formats, with or without their feature.
            return false;
    }
}

bool supportsBlending(WGPUTextureFormat format, const DeviceCapabilities &capabilities) {
    switch (format) {
        case WGPUTextureFormat_R8Unorm:
        case WGPUTextureFormat_RG8Unorm:
        case WGPUTextureFormat_RGBA8Unorm:
        case WGPUTextureFormat_RGBA8UnormSrgb:
        case WGPUTextureFormat_BGRA8Unorm:
        case WGPUTextureFormat_BGRA8UnormSrgb:
        case WGPUTextureFormat_RGB10A2Unorm:
        case WGPUTextureFormat_R16Float:
        case WGPUTextureFormat_RG16Float:
        case WGPUTextureFormat_RGBA16Float:
            return true;
        case WGPUTextureFormat_R16Unorm:
        case WGPUTextureFormat_RG16Unorm:
        case WGPUTextureFormat_RGBA16Unorm:
            return capabilities.unorm16Formats;
        case WGPUTextureFormat_R32Float:
        case WGPUTextureFormat_RG32Float:
        case WGPUTextureFormat_RGBA32Float:
            return capabilities.float32Blendable;
        default:
            return false;
    }
}

bool supportsBlending(WGPUDevice device, WGPUTextureFormat format) {
    if (!device) {
        return false;
    }
    DeviceCapabilities capabilities;
    capabilities.unorm16Formats =
        wgpuDeviceHasFeature(device, WGPUFeatureName_TextureFormatsTier1) ||
        wgpuDeviceHasFeature(device, WGPUFeatureName_Unorm16TextureFormats);
    capabilities.float32Blendable = wgpuDeviceHasFeature(device, WGPUFeatureName_Float32Blendable) != 0;
    return supportsBlending(format, capabilities);
}

TextureUsage coreUsage(WGPUTextureUsage usage) {
    TextureUsage result = TextureUsage::Unknown;
    if (usage & WGPUTextureUsage_TextureBinding) {
        result = result | TextureUsage::ShaderRead;
    }
    if (usage & WGPUTextureUsage_StorageBinding) {
        result = result | TextureUsage::ShaderWrite;
    }
    if (usage & WGPUTextureUsage_RenderAttachment) {
        result = result | TextureUsage::RenderTarget;
    }
    return result;
}

} // namespace ipr::webgpu
