//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/PixelFormat.h"
#include <cstring>
#if defined(__wasm_simd128__)
    #include <wasm_simd128.h>
#endif

namespace ipr::webgl {

TextureFormat textureFormat(PixelFormat format, const DeviceCapabilities &capabilities) {
    switch (format) {
        case PixelFormat::BGRA8Unorm:
            return TextureFormat::RGBA8;
        case PixelFormat::RGBA16Float:
            return TextureFormat::RGBA16Float;
        case PixelFormat::RGBA32Float:
            return TextureFormat::RGBA32Float;
        case PixelFormat::R32Float:
            return TextureFormat::R32Float;
        case PixelFormat::RGB10A2Unorm:
            return TextureFormat::RGB10A2;
        case PixelFormat::RG16Float:
            return TextureFormat::RG16Float;
        case PixelFormat::R16Unorm:
        case PixelFormat::RGBA16Unorm:
        case PixelFormat::Invalid:
            return TextureFormat::Undefined;
    }
    (void)capabilities;
    return TextureFormat::Undefined;
}

PixelFormat corePixelFormat(TextureFormat format) {
    switch (format) {
        case TextureFormat::RGBA8:
            return PixelFormat::BGRA8Unorm;
        case TextureFormat::RGBA16Float:
            return PixelFormat::RGBA16Float;
        case TextureFormat::RGBA32Float:
            return PixelFormat::RGBA32Float;
        case TextureFormat::R32Float:
            return PixelFormat::R32Float;
        case TextureFormat::RGB10A2:
            return PixelFormat::RGB10A2Unorm;
        case TextureFormat::RG16Float:
            return PixelFormat::RG16Float;
        case TextureFormat::R8:
        case TextureFormat::Undefined:
            return PixelFormat::Invalid;
    }
    return PixelFormat::Invalid;
}

DestinationPrecision destinationPrecision(TextureFormat format) {
    switch (format) {
        case TextureFormat::RGBA8:
            return DestinationPrecision::Unorm8;
        case TextureFormat::RGBA16Float:
            return DestinationPrecision::Float16;
        case TextureFormat::RGBA32Float:
            return DestinationPrecision::Float32;
        default:
            return DestinationPrecision::Unknown;
    }
}

uint32_t bytesPerTexel(TextureFormat format) {
    switch (format) {
        case TextureFormat::R8:
            return 1;
        case TextureFormat::RGBA8:
        case TextureFormat::R32Float:
        case TextureFormat::RGB10A2:
        case TextureFormat::RG16Float:
            return 4;
        case TextureFormat::RGBA16Float:
            return 8;
        case TextureFormat::RGBA32Float:
            return 16;
        case TextureFormat::Undefined:
            return 0;
    }
    return 0;
}

GLenum internalFormat(TextureFormat format) {
    switch (format) {
        case TextureFormat::RGBA8:
            return GL_RGBA8;
        case TextureFormat::RGBA16Float:
            return GL_RGBA16F;
        case TextureFormat::RGBA32Float:
            return GL_RGBA32F;
        case TextureFormat::R32Float:
            return GL_R32F;
        case TextureFormat::RGB10A2:
            return GL_RGB10_A2;
        case TextureFormat::RG16Float:
            return GL_RG16F;
        case TextureFormat::R8:
            return GL_R8;
        case TextureFormat::Undefined:
            return GL_NONE;
    }
    return GL_NONE;
}

GLenum uploadFormat(TextureFormat format) {
    switch (format) {
        case TextureFormat::R32Float:
        case TextureFormat::R8:
            return GL_RED;
        case TextureFormat::RG16Float:
            return GL_RG;
        default:
            return GL_RGBA;
    }
}

GLenum uploadType(TextureFormat format) {
    switch (format) {
        case TextureFormat::RGBA16Float:
        case TextureFormat::RG16Float:
            return GL_HALF_FLOAT;
        case TextureFormat::RGBA32Float:
        case TextureFormat::R32Float:
            return GL_FLOAT;
        case TextureFormat::RGB10A2:
            return GL_UNSIGNED_INT_2_10_10_10_REV;
        default:
            return GL_UNSIGNED_BYTE;
    }
}

bool isRenderable(TextureFormat format, const DeviceCapabilities &capabilities) {
    switch (format) {
        case TextureFormat::RGBA8:
        case TextureFormat::RGB10A2:
        case TextureFormat::R8:
            return true;
        case TextureFormat::RGBA16Float:
            return capabilities.renderableFloat16();
        case TextureFormat::RG16Float:
        case TextureFormat::RGBA32Float:
        case TextureFormat::R32Float:
            return capabilities.colorBufferFloat;
        case TextureFormat::Undefined:
            return false;
    }
    return false;
}

bool supportsBlending(TextureFormat format, const DeviceCapabilities &capabilities) {
    switch (format) {
        case TextureFormat::RGBA8:
        case TextureFormat::RGB10A2:
        case TextureFormat::R8:
        case TextureFormat::RGBA16Float:
        case TextureFormat::RG16Float:
            return isRenderable(format, capabilities);
        case TextureFormat::RGBA32Float:
        case TextureFormat::R32Float:
            return capabilities.colorBufferFloat && capabilities.float32Blendable;
        case TextureFormat::Undefined:
            return false;
    }
    return false;
}

bool isFilterable(TextureFormat format, const DeviceCapabilities &capabilities) {
    switch (format) {
        case TextureFormat::RGBA32Float:
        case TextureFormat::R32Float:
            return capabilities.float32Filterable;
        case TextureFormat::Undefined:
            return false;
        default:
            return true;
    }
}

TextureUsage coreUsage(uint8_t usage) {
    TextureUsage result = TextureUsage::Unknown;
    if (usage & kTextureUsageSampled) {
        result = result | TextureUsage::ShaderRead;
    }
    if (usage & kTextureUsageRenderAttachment) {
        result = result | TextureUsage::RenderTarget;
    }
    return result;
}

void swizzleBGRA8(const uint8_t *bgra, uint8_t *rgba, size_t count) {
    size_t index = 0;
    #if defined(__wasm_simd128__)
    for (; index + 4 <= count; index += 4) {
        const v128_t texels = wasm_v128_load(bgra + index * 4);
        const v128_t swapped = wasm_i8x16_shuffle(texels, texels, 2, 1, 0, 3, 6, 5, 4, 7, 10, 9, 8, 11, 14, 13, 12, 15);
        wasm_v128_store(rgba + index * 4, swapped);
    }
    #endif
    for (; index < count; ++index) {
        const uint8_t *from = bgra + index * 4;
        uint8_t *to = rgba + index * 4;
        const uint8_t blue = from[0];
        to[0] = from[2];
        to[1] = from[1];
        to[2] = blue;
        to[3] = from[3];
    }
}

} // namespace ipr::webgl
