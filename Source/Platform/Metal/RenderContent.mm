//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/RenderContent.h"
#include "Rendering/Projection.h"
#include <cmath>

namespace ipr::metal {

namespace {

simd_float2 vector(const std::array<float, 2> &value) {
    return simd_make_float2(value[0], value[1]);
}

simd_float4 vector(const std::array<float, 4> &value) {
    return simd_make_float4(value[0], value[1], value[2], value[3]);
}

} // namespace

shader::SDFFieldInput fieldInput(const ipr::rendering::SDFFieldRead &read) {
    shader::SDFFieldInput input = {};
    input.atlasRectPx = vector(read.atlasRectPx);
    input.sampleRectPx = vector(read.sampleRectPx);
    input.frameMin = vector(read.frameMin);
    input.frameMax = vector(read.frameMax);
    input.elementMatrix = vector(read.elementMatrix);
    input.elementOffset = vector(read.elementOffset);
    input.halfSize = vector(read.halfSize);
    input.radii = vector(read.radii);
    input.gradientMatrix = vector(read.gradientMatrix);
    input.blend = vector(read.blend);
    input.ovalization = read.ovalization;
    input.perCorner = read.perCorner;
    input.inlined = read.inlined;
    input.present = read.present;
    return input;
}

shader::SDFFieldInput fieldInput(const RenderContent &content, double renderScale) {
    return fieldInput(ipr::rendering::sdfFieldRead(content, renderScale));
}

SubcontentRegion contentRegion(const RenderContent &content, double renderScale) {
    const auto read = ipr::rendering::renderContentRegion(content, renderScale);
    SubcontentRegion region;
    region.frameMinPx = vector(read.frameMinPx);
    region.frameMaxPx = vector(read.frameMaxPx);
    region.atlasRectPx = vector(read.atlasRectPx);
    region.sampleRectPx = vector(read.sampleRectPx);
    region.atlasRect = vector(read.atlasRect);
    region.sampleRect = vector(read.sampleRect);
    region.sourcePixelWidth = read.sourcePixelWidth;
    region.sourcePixelHeight = read.sourcePixelHeight;
    region.framePixelWidth = read.framePixelWidth;
    region.framePixelHeight = read.framePixelHeight;
    region.scaleX = read.scaleX;
    region.scaleY = read.scaleY;
    return region;
}

} // namespace ipr::metal
