//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Filters/GlassDraw.h"
#include "Metal/RenderContent.h"

namespace ipr::metal {

namespace {

simd_float2 vector(const std::array<float, 2> &value) {
    return simd_make_float2(value[0], value[1]);
}

simd_float4 vector(const std::array<float, 4> &value) {
    return simd_make_float4(value[0], value[1], value[2], value[3]);
}

} // namespace

shader::GlassDrawUniforms glassDrawUniforms(const ipr::rendering::GlassDrawGeometry &geometry) {
    shader::GlassDrawUniforms uniforms = {};
    uniforms.field = fieldInput(geometry.field);
    uniforms.sourceMap = vector(geometry.sourceMap);
    uniforms.sourceTextureMap = vector(geometry.sourceTextureMap);
    uniforms.sourceClamp = vector(geometry.sourceClamp);
    uniforms.shapeMap = vector(geometry.shapeMap);
    uniforms.shapeClamp = vector(geometry.shapeClamp);
    uniforms.quad = vector(geometry.quad);
    uniforms.partHalfExtent = vector(geometry.partHalfExtent);
    uniforms.partInner = vector(geometry.partInner);
    uniforms.outerRect = vector(geometry.outerRect);
    uniforms.perCorner = geometry.perCorner;
    uniforms.nineParts = geometry.nineParts;
    uniforms.drawsCenter = geometry.drawsCenter;
    uniforms.outerParts = geometry.outerParts;
    uniforms.edrScale = geometry.edrScale;
    return uniforms;
}

} // namespace ipr::metal
