//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/GradientDraw.h"
#import <Metal/Metal.h>
#include <cstdint>
#include <span>

namespace ipr::metal {

/// A gradient layer's colour map (`rendering::GradientColorMap`) as a sampled 256 x 1 RGBA16Float texture:
/// the one upload of 2 KiB a new map costs. Nil when it cannot be allocated.
id<MTLTexture> createGradientColorMapTexture(id<MTLDevice> device, const ipr::rendering::GradientColorMap &map);

/// A pointwise filter's colour map as a sampled `width` x `height` BGRA8Unorm texture from premultiplied
/// BGRA8 texels (`bytesPerRow = width * 4`). Nil when it cannot be allocated.
id<MTLTexture> createColorMapTexture(id<MTLDevice> device, uint32_t width, uint32_t height, std::span<const uint8_t> pixels);

/// Creates the 32 x 32 BGRA8Unorm gradient dither noise texture (`rendering::gradientNoiseTexels`).
/// Nil when it cannot be allocated.
id<MTLTexture> createGradientNoiseTexture(id<MTLDevice> device);

} // namespace ipr::metal
