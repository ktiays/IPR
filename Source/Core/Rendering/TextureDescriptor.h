//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <cstdint>

namespace ipr {

enum class PixelFormat {
    Invalid,
    BGRA8Unorm,
    R16Unorm,
    R32Float,
    RGBA16Unorm,
    RGBA16Float,
    RGBA32Float,
    /// Ten bits per color channel and two of alpha, unsigned normalized (used by encoded contents).
    RGB10A2Unorm,
    /// Two 16-bit floating-point channels for luminance and alpha (used by encoded contents).
    RG16Float,
};

/// The precision of the surface a frame is drawn into, as the backend classifies its native format.
enum class DestinationPrecision {
    /// No destination is known.
    Unknown,
    /// Eight bits per channel, unsigned normalized (BGRA8, RGBA8 and their sRGB variants).
    Unorm8,
    /// Ten bits per colour channel and two of alpha, unsigned normalized (RGB10A2, BGR10A2).
    Unorm10,
    /// Sixteen bits per channel, unsigned normalized.
    Unorm16,
    /// Sixteen-bit floating point per channel.
    Float16,
    /// More precision than any display format.
    Float32,
    /// The extended-range ten-bit formats.
    ExtendedRange,
};

inline PixelFormat intermediatePixelFormat(DestinationPrecision precision) {
    switch (precision) {
        case DestinationPrecision::Unorm8:
            return PixelFormat::BGRA8Unorm;
        case DestinationPrecision::Float16:
        case DestinationPrecision::ExtendedRange:
            return PixelFormat::RGBA16Float;
        case DestinationPrecision::Unorm10:
        case DestinationPrecision::Unorm16:
            return PixelFormat::RGBA16Unorm;
        case DestinationPrecision::Unknown:
        case DestinationPrecision::Float32:
            return PixelFormat::RGBA16Unorm;
    }
    return PixelFormat::RGBA16Unorm;
}

enum class TextureUsage : uint8_t {
    Unknown = 0,
    ShaderRead = 1 << 0,
    ShaderWrite = 1 << 1,
    RenderTarget = 1 << 2,
};

inline TextureUsage operator|(TextureUsage lhs, TextureUsage rhs) {
    return static_cast<TextureUsage>(static_cast<uint8_t>(lhs) | static_cast<uint8_t>(rhs));
}

struct TextureDescriptor {
    PixelFormat pixelFormat = PixelFormat::Invalid;
    TextureUsage usage = TextureUsage::ShaderRead;
};

} // namespace ipr
