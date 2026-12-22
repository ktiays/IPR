//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/Shadow/PathShadow.h"
#include <cstdint>
#include <vector>

namespace ipr::rendering {

std::vector<uint8_t> resampleShadowMask(
    const std::vector<uint8_t> &pixels,
    int width,
    int height,
    int targetWidth,
    int targetHeight
);

/// Separable 8-bit convolution of `mask` along rows then columns using normalized floating-point
/// `kernel` (zero outside bounds, rounded and clamped to [0, 255]).
void convolveShadowMask(std::vector<uint8_t> &mask, int width, int height, const std::vector<float> &kernel);

std::vector<uint8_t> blurredPathShadowMask(const PathShadowRaster &raster);

} // namespace ipr::rendering
