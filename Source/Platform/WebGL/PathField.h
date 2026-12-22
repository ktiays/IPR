//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Path/PathTopology.h"
#include "WebGL/FrameEncoder.h"
#include "WebGL/PixelFormat.h"
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace ipr::webgl {

/// Parameters for exact path-field coverage rasterization,
/// matching `Metal/Shaders/PathField.metal` and `WebGPU/Shaders/PathField.wgsl`.
struct PathFieldParameters {
    uint32_t width = 0;
    uint32_t height = 0;
    /// The path pixel written at the raster's first texel: a region of a larger raster evaluated in place.
    std::array<float, 2> origin{0, 0};
    /// Premultiplied colors.
    std::array<float, 4> fillColor{0, 0, 0, 0};
    std::array<float, 4> strokeColor{0, 0, 0, 0};
};

/// Whether `format` is an atlas format supported by `rasterizePathField` (`RGBA8` or `RGBA16Float`).
bool supportsPathFieldFormat(TextureFormat format);

/// Rasterizes prepared path `segments` into `bytes` (`RGBA8` or `RGBA16Float` tightly packed top-down rows)
/// using `PathField`'s 16 x 16 tile-binned exact pixel-area coverage algorithm.
bool rasterizePathField(
    std::span<const path::PathSegment> segments,
    const PathFieldParameters &parameters,
    TextureFormat format,
    std::vector<uint8_t> &bytes
);

/// Rasterizes `segments` on the host and records the upload into `target` at (`x`, `y`) in frame order.
class PathFieldRasterizer {
public:
    PathFieldRasterizer() = default;
    PathFieldRasterizer(const PathFieldRasterizer &) = delete;
    PathFieldRasterizer &operator=(const PathFieldRasterizer &) = delete;

    static bool supportsFormat(TextureFormat format) { return supportsPathFieldFormat(format); }

    bool record(
        FrameEncoder &encoder,
        std::span<const path::PathSegment> segments,
        const PathFieldParameters &parameters,
        const rendering::SurfaceRef &target,
        uint32_t x,
        uint32_t y
    );
};

} // namespace ipr::webgl
