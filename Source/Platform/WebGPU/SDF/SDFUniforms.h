//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SDFDraw.h"
#include "Rendering/SDFField.h"
#include <array>
#include <cstddef>
#include <cstdint>

namespace ipr::webgpu {

// The SDF shaders' storage buffers (`Shaders/SDFElement.wgsl`, `SDFEffect.wgsl`, `SDFField.wgsl` and
// `CompositeSDFEffect.wgsl`) in WGSL's storage layout, with Metal's conversions (`fieldInput`,
// `SDFFieldPass.mm`'s `elementUniforms` and `encodeSDFEffectDraws`). The layouts were read with `tint_info`
// from the modules as the backend assembles them.

/// `SDFFieldInput` (SDFElement.wgsl): Core's field read in the shaders' layout (Metal's `fieldInput`).
struct SDFFieldData {
    std::array<float, 4> atlasRectPx{};
    std::array<float, 4> sampleRectPx{};
    std::array<float, 2> frameMin{};
    std::array<float, 2> frameMax{};
    std::array<float, 4> elementMatrix{};
    std::array<float, 2> elementOffset{};
    std::array<float, 2> halfSize{};
    std::array<float, 4> radii{};
    std::array<float, 4> gradientMatrix{};
    std::array<float, 2> blend{};
    float ovalization = 0;
    int32_t perCorner = 0;
    int32_t inlined = 0;
    int32_t present = 0;
    std::array<int32_t, 2> padding{};
};
static_assert(sizeof(SDFFieldData) == 144, "WGSL's storage layout of SDFFieldInput");
static_assert(offsetof(SDFFieldData, elementMatrix) == 48);
static_assert(offsetof(SDFFieldData, radii) == 80);
static_assert(offsetof(SDFFieldData, blend) == 112);
static_assert(offsetof(SDFFieldData, present) == 132);

inline SDFFieldData sdfFieldData(const rendering::SDFFieldRead &read) {
    SDFFieldData data;
    data.atlasRectPx = read.atlasRectPx;
    data.sampleRectPx = read.sampleRectPx;
    data.frameMin = read.frameMin;
    data.frameMax = read.frameMax;
    data.elementMatrix = read.elementMatrix;
    data.elementOffset = read.elementOffset;
    data.halfSize = read.halfSize;
    data.radii = read.radii;
    data.gradientMatrix = read.gradientMatrix;
    data.blend = read.blend;
    data.ovalization = read.ovalization;
    data.perCorner = read.perCorner;
    data.inlined = read.inlined;
    data.present = read.present;
    return data;
}

/// `SDFElementVertex` (SDFField.wgsl, binding 0): Core's vertex has the shader's layout, so a draw's vertices
/// are uploaded unchanged.
static_assert(sizeof(rendering::SDFElementVertex) == 16, "WGSL's storage layout of SDFElementVertex");
static_assert(offsetof(rendering::SDFElementVertex, coordinate) == 8);

/// `SDFElementUniforms` (SDFField.wgsl, binding 1; Metal's `shader::SDFElementUniforms`).
struct SDFElementData {
    std::array<float, 4> radii{};
    std::array<float, 4> gradientMatrix{};
    std::array<float, 2> halfSize{};
    std::array<float, 2> blend{};
    std::array<float, 2> targetSize{};
    float ovalization = 0;
    float smoothness = 0;
    int32_t perCorner = 0;
    /// Nonzero for nine-part edge or center cells evaluated with the box distance function.
    int32_t box = 0;
    std::array<int32_t, 2> padding{};
};
static_assert(sizeof(SDFElementData) == 80, "WGSL's storage layout of SDFElementUniforms");
static_assert(offsetof(SDFElementData, targetSize) == 48);
static_assert(offsetof(SDFElementData, box) == 68);

/// `element`'s uniforms (Metal's `elementUniforms`), for its corner vertices or, with `box`, its box vertices.
inline SDFElementData sdfElementData(const rendering::SDFElementDraw &element, bool box) {
    SDFElementData data;
    data.radii = element.radii;
    data.gradientMatrix = element.gradientMatrix;
    data.halfSize = element.halfSize;
    data.blend = element.cornerBlend;
    data.targetSize = element.targetSize;
    data.ovalization = element.ovalization;
    data.smoothness = element.smoothness;
    data.perCorner = element.perCorner ? 1 : 0;
    data.box = box ? 1 : 0;
    return data;
}

/// `SDFGlassDisplacementUniforms` (SDFEffect.wgsl).
struct SDFGlassDisplacementData {
    SDFFieldData field;
    std::array<float, 4> parameters{};
    std::array<float, 2> rotation{};
    std::array<float, 2> padding{};
};
static_assert(sizeof(SDFGlassDisplacementData) == 176, "WGSL's storage layout of SDFGlassDisplacementUniforms");
static_assert(offsetof(SDFGlassDisplacementData, rotation) == 160);

inline SDFGlassDisplacementData sdfGlassDisplacementData(const rendering::SDFFieldRead &field, const rendering::SDFGlassDisplacementDraw &draw) {
    SDFGlassDisplacementData data;
    data.field = sdfFieldData(field);
    data.parameters = draw.parameters;
    data.rotation = draw.rotation;
    return data;
}

/// `SDFKeyFillHighlightUniforms` (SDFEffect.wgsl).
struct SDFKeyFillHighlightData {
    SDFFieldData field;
    std::array<float, 4> first{};
    std::array<float, 4> second{};
    std::array<float, 2> firstDirection{};
    std::array<float, 2> secondDirection{};
    std::array<float, 4> firstColor{};
    std::array<float, 4> secondColor{};
    float curvature = 0;
    float effectOffset = 0;
    int32_t normalizesDistance = 0;
    float padding = 0;
};
static_assert(sizeof(SDFKeyFillHighlightData) == 240, "WGSL's storage layout of SDFKeyFillHighlightUniforms");
static_assert(offsetof(SDFKeyFillHighlightData, firstDirection) == 176);
static_assert(offsetof(SDFKeyFillHighlightData, firstColor) == 192);
static_assert(offsetof(SDFKeyFillHighlightData, curvature) == 224);

inline SDFKeyFillHighlightData sdfKeyFillHighlightData(const rendering::SDFFieldRead &field, const rendering::SDFKeyFillHighlightDraw &draw) {
    SDFKeyFillHighlightData data;
    data.field = sdfFieldData(field);
    data.first = draw.first;
    data.second = draw.second;
    data.firstDirection = draw.firstDirection;
    data.secondDirection = draw.secondDirection;
    data.firstColor = draw.firstColor;
    data.secondColor = draw.secondColor;
    data.curvature = draw.curvature;
    data.effectOffset = draw.effectOffset;
    data.normalizesDistance = draw.normalizesDistance ? 1 : 0;
    return data;
}

/// `SDFDiffuseKeyFillHighlightUniforms` (SDFEffect.wgsl).
struct SDFDiffuseKeyFillHighlightData {
    SDFFieldData field;
    std::array<float, 4> key{};
    std::array<float, 4> fill{};
    std::array<float, 4> diffuseKey{};
    std::array<float, 4> diffuseFill{};
    std::array<float, 4> keyColor{};
    std::array<float, 4> fillColor{};
    std::array<float, 2> keyDirection{};
    float curvature = 0;
    float effectOffset = 0;
    int32_t normalizesDistance = 0;
    std::array<int32_t, 3> padding{};
};
static_assert(sizeof(SDFDiffuseKeyFillHighlightData) == 272, "WGSL's storage layout of SDFDiffuseKeyFillHighlightUniforms");
static_assert(offsetof(SDFDiffuseKeyFillHighlightData, keyDirection) == 240);
static_assert(offsetof(SDFDiffuseKeyFillHighlightData, normalizesDistance) == 256);

inline SDFDiffuseKeyFillHighlightData sdfDiffuseKeyFillHighlightData(
    const rendering::SDFFieldRead &field,
    const rendering::SDFDiffuseKeyFillHighlightDraw &draw
) {
    SDFDiffuseKeyFillHighlightData data;
    data.field = sdfFieldData(field);
    data.key = draw.key;
    data.fill = draw.fill;
    data.diffuseKey = draw.diffuseKey;
    data.diffuseFill = draw.diffuseFill;
    data.keyColor = draw.keyColor;
    data.fillColor = draw.fillColor;
    data.keyDirection = draw.keyDirection;
    data.curvature = draw.curvature;
    data.effectOffset = draw.effectOffset;
    data.normalizesDistance = draw.normalizesDistance ? 1 : 0;
    return data;
}

/// `SDFVisualizationUniforms` (SDFEffect.wgsl).
struct SDFVisualizationData {
    SDFFieldData field;
    float frequency = 0;
    float effectOffset = 0;
    std::array<float, 2> padding{};
};
static_assert(sizeof(SDFVisualizationData) == 160, "WGSL's storage layout of SDFVisualizationUniforms");
static_assert(offsetof(SDFVisualizationData, frequency) == 144);

inline SDFVisualizationData sdfVisualizationData(const rendering::SDFFieldRead &field, const rendering::SDFVisualizationDraw &draw) {
    SDFVisualizationData data;
    data.field = sdfFieldData(field);
    data.frequency = draw.frequency;
    data.effectOffset = draw.effectOffset;
    return data;
}

/// `sdfInputSize` (CompositeSDFEffect.wgsl, group 1 binding 6): Metal's `inputSize`, the effect's input in
/// pixels, padded to a storage buffer's 16 bytes.
struct SDFInputSizeData {
    std::array<float, 2> size{};
    std::array<float, 2> padding{};
};
static_assert(sizeof(SDFInputSizeData) == 16);

} // namespace ipr::webgpu
