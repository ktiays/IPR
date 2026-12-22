//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/TextureDescriptor.h"
#include "WebGPU/Device.h"
#include <webgpu/webgpu.h>
#include <cstdint>

namespace ipr::webgpu {

/// The WebGPU format of a Core format, or `WGPUTextureFormat_Undefined` when the device lacks it
///. Core is never handed a substitute it did not choose.
WGPUTextureFormat textureFormat(PixelFormat format, const DeviceCapabilities &capabilities);

/// The Core format of a WebGPU format, or `PixelFormat::Invalid` for one Core has no counterpart for.
PixelFormat corePixelFormat(WGPUTextureFormat format);

/// The precision class of a destination format: a canvas or surface is `bgra8unorm`, `rgba8unorm` or
/// `rgba16float`, so Core's intermediates on WebGPU are BGRA8Unorm or RGBA16Float.
DestinationPrecision destinationPrecision(WGPUTextureFormat format);

/// Bytes per texel of the formats the backend allocates; 0 for any other.
uint32_t bytesPerTexel(WGPUTextureFormat format);

/// Whether the device can bind `format` as a write-only storage texture.
bool supportsStorage(WGPUTextureFormat format, const DeviceCapabilities &capabilities);

/// Whether `format` can be a blended color target under `capabilities` or on `device`.
bool supportsBlending(WGPUTextureFormat format, const DeviceCapabilities &capabilities);
bool supportsBlending(WGPUDevice device, WGPUTextureFormat format);

/// The Core usage of a WebGPU usage set.
TextureUsage coreUsage(WGPUTextureUsage usage);

} // namespace ipr::webgpu
