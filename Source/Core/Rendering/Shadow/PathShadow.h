//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Path/Path.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace ipr::rendering {

struct ShadowInterval {
    double start = 0;
    double end = 0;
};

/// CPU-rasterized shadow-path coverage buffer before the backend's convolution. Pixels are
/// top-down R8 coverage; image execution owns convolution and texture storage.
struct PathShadowRaster {
    std::vector<uint8_t> pixels;
    int width = 0;
    int height = 0;
    int originX = 0;
    int originY = 0;
    double scale = 1;
    float sigma = 0;
    int blurredWidth = 0;
    int blurredHeight = 0;
    bool punchout = false;
    std::vector<ShadowInterval> horizontalIntervals;
    std::vector<ShadowInterval> verticalIntervals;

    /// Original local coordinate to the compressed raster's texel-edge coordinate.
    Point pixelCoordinate(Point point) const;
};

std::optional<Rect> shadowPathBounds(const Path &path);

std::optional<PathShadowRaster>
rasterizeShadowPath(const Path &path, double radius, double contentsScale, bool punchout);

std::vector<float> shadowGaussianKernel(float sigma);

} // namespace ipr::rendering
