//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/GlassDraw.h"
#include "WebGL/SDF/SDFUniforms.h"
#include <array>
#include <cstddef>
#include <cstdint>

namespace ipr::webgl {

/// `GlassBackgroundParams` (`Shaders/Glass.glsl`) in `std140`: identical 16-byte-aligned layout as Core.
using GlassBackgroundData = rendering::GlassBackgroundParams;
static_assert(sizeof(GlassBackgroundData) == 29 * 16, "std140 layout of GlassBackgroundParams");

/// `GlassDrawUniforms` (`Shaders/Glass.glsl`) in `std140`.
struct GlassDrawData {
    SDFFieldData field;
    std::array<float, 4> sourceMap{};
    std::array<float, 4> sourceTextureMap{};
    std::array<float, 4> sourceClamp{};
    std::array<float, 4> shapeMap{};
    std::array<float, 4> shapeClamp{};
    std::array<float, 4> quad{};
    std::array<float, 2> partHalfExtent{};
    std::array<float, 2> partInner{};
    std::array<float, 4> outerRect{};
    int32_t perCorner = 0;
    int32_t nineParts = 0;
    int32_t drawsCenter = 0;
    int32_t outerParts = 0;
    float edrScale = 1;
    std::array<int32_t, 3> padding{};
};
static_assert(sizeof(GlassDrawData) == 304, "std140 layout of GlassDrawUniforms");
static_assert(offsetof(GlassDrawData, sourceMap) == 144);
static_assert(offsetof(GlassDrawData, quad) == 224);
static_assert(offsetof(GlassDrawData, partHalfExtent) == 240);
static_assert(offsetof(GlassDrawData, outerRect) == 256);
static_assert(offsetof(GlassDrawData, perCorner) == 272);
static_assert(offsetof(GlassDrawData, edrScale) == 288);

inline GlassDrawData glassDrawData(const rendering::GlassDrawGeometry &geometry) {
    GlassDrawData data;
    data.field = sdfFieldData(geometry.field);
    data.sourceMap = geometry.sourceMap;
    data.sourceTextureMap = geometry.sourceTextureMap;
    data.sourceClamp = geometry.sourceClamp;
    data.shapeMap = geometry.shapeMap;
    data.shapeClamp = geometry.shapeClamp;
    data.quad = geometry.quad;
    data.partHalfExtent = geometry.partHalfExtent;
    data.partInner = geometry.partInner;
    data.outerRect = geometry.outerRect;
    data.perCorner = geometry.perCorner;
    data.nineParts = geometry.nineParts;
    data.drawsCenter = geometry.drawsCenter;
    data.outerParts = geometry.outerParts;
    data.edrScale = geometry.edrScale;
    return data;
}

/// `GlassForegroundParams` (`Shaders/Glass.glsl`) in `std140`: identical 16-byte-aligned layout as Core.
using GlassForegroundData = rendering::GlassForegroundParams;
static_assert(sizeof(GlassForegroundData) == 5 * 16, "std140 layout of GlassForegroundParams");

} // namespace ipr::webgl
