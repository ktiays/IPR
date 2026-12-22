//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/TextureDescriptor.h"
#include "WebGL/Device.h"
#include <cstdint>

namespace ipr::webgl {

/// The texture formats the backend allocates.
/// WebGL 2 has no BGRA8 format: Core's BGRA8Unorm is `RGBA8`, and host bytes in BGRA order are swizzled
/// on upload (`uploadBGRA8`).
enum class TextureFormat : uint8_t {
    Undefined,
    RGBA8,
    RGBA16Float,
    RGBA32Float,
    R32Float,
    RGB10A2,
    RG16Float,
    R8,
};

/// The format of a Core format, or `Undefined` when WebGL 2 or the context lacks it. Core is never handed a
/// substitute it did not choose: RGBA16Unorm and R16Unorm have no WebGL 2 format.
TextureFormat textureFormat(PixelFormat format, const DeviceCapabilities &capabilities);
/// The Core format of a format, or `PixelFormat::Invalid` for R8, which Core does not name.
PixelFormat corePixelFormat(TextureFormat format);
/// The precision class of a destination format: a WebGL 2 canvas is 8-bit.
DestinationPrecision destinationPrecision(TextureFormat format);
uint32_t bytesPerTexel(TextureFormat format);

/// `glTexStorage2D`'s internal format, and `glTexSubImage2D`'s format and type for host bytes.
GLenum internalFormat(TextureFormat format);
GLenum uploadFormat(TextureFormat format);
GLenum uploadType(TextureFormat format);

/// Whether the context can render into `format`, blend onto it, and filter it linearly.
bool isRenderable(TextureFormat format, const DeviceCapabilities &capabilities);
bool supportsBlending(TextureFormat format, const DeviceCapabilities &capabilities);
bool isFilterable(TextureFormat format, const DeviceCapabilities &capabilities);

/// Usages a texture is created for. GL fixes none of them, but the frame encoder checks transitions
/// against them as WebGPU's does, and `isSampleable` reads them: the canvas's drawing buffer cannot be
/// sampled.
enum TextureUsageFlags : uint8_t {
    kTextureUsageNone = 0,
    kTextureUsageSampled = 1,
    kTextureUsageRenderAttachment = 2,
    kTextureUsageCopySource = 4,
    kTextureUsageCopyDestination = 8,
    kTextureUsageAll = 15,
};

/// The Core usage of a usage set.
TextureUsage coreUsage(uint8_t usage);

/// Copies `count` BGRA8 texels into `rgba` in RGBA order.
void swizzleBGRA8(const uint8_t *bgra, uint8_t *rgba, size_t count);

} // namespace ipr::webgl
