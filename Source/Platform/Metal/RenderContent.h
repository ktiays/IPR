//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <array>

#include <simd/simd.h>
#include "Metal/Geometry.h"
#include "Rendering/RenderContent.h"
#include "Rendering/RenderContentRegion.h"
#include "Scene/LayerOutput.h"
#include "Metal/Shaders/ShaderTypes.h"
#include "Metal/PixelFormat.h"
#include "Metal/RenderContext.h"
#include "Rendering/CornerMask/MaskCorners.h"
#include "Rendering/RenderContentGeometry.h"
#include "Rendering/FilterNode.h"
#include <algorithm>
#include <memory>
#include <vector>

namespace ipr::metal {

struct SubcontentRegion {
    simd_float2 frameMinPx;
    simd_float2 frameMaxPx;
    /// Source texel rect mapped onto the frame (minX, minY, maxX, maxY).
    simd_float4 atlasRectPx;
    /// Initialised source texel bounds (minX, minY, maxX, maxY; max exclusive).
    simd_float4 sampleRectPx;
    /// The same two rects normalised to [0, 1] for hardware sampling.
    simd_float4 atlasRect;
    simd_float4 sampleRect;
    double sourcePixelWidth;
    double sourcePixelHeight;
    double framePixelWidth;
    double framePixelHeight;
    double scaleX;
    double scaleY;

    /// The region as a pass's uniforms carry it.
    shader::InputRegion inputRegion() const { return {atlasRect, sampleRect, frameMinPx, frameMaxPx}; }
};

using ipr::rendering::CaptureTarget;
using ipr::rendering::DeferredGroup;
using ipr::rendering::PixelEdges;
using ipr::rendering::RenderContent;

/// The texture of an entry's or a capture's surface; nil for none.
inline id<MTLTexture> texture(const RenderContent &content) {
    return texture(content.surface);
}
inline id<MTLTexture> texture(const CaptureTarget &capture) {
    return texture(capture.surface);
}

/// The region an entry covers, expressed for a pass: Core's `rendering::renderContentRegion` in shader
/// vectors.
SubcontentRegion contentRegion(const RenderContent &content, double renderScale);

/// How a pass reads an entry as a field: Core's `rendering::sdfFieldRead` in the shader's layout.
shader::SDFFieldInput fieldInput(const RenderContent &content, double renderScale);
shader::SDFFieldInput fieldInput(const ipr::rendering::SDFFieldRead &read);

/// An entry's edge coverage as the composite instance carries it.
inline simd_float4 edgeCoverage(const RenderContent &content) {
    return simd_make_float4(content.edgeCoverage[0], content.edgeCoverage[1], content.edgeCoverage[2], content.edgeCoverage[3]);
}

/// The capture's surface texel holding the destination pixel at the origin.
inline simd_double2 texelOrigin(const CaptureTarget &capture) {
    const Point origin = capture.texelOrigin();
    return simd_make_double2(origin.x, origin.y);
}

inline simd_int4 pixelEdges(const PixelEdges &edges) {
    return simd_make_int4(edges.minX, edges.minY, edges.maxX, edges.maxY);
}
inline PixelEdges pixelEdges(simd_int4 edges) {
    return {edges.x, edges.y, edges.z, edges.w};
}

/// One clip's shader data, its scale divided by `divisor` (target pixels per local unit).
inline shader::RoundedClipData roundedClipData(const ipr::rendering::RoundedClip &clip, simd_double2 divisor) {
    shader::RoundedClipData data = {
        simd_make_float4((float)clip.center.x, (float)clip.center.y, clip.halfSize.width, clip.halfSize.height),
        simd_make_float4(clip.radii.topLeft, clip.radii.bottomLeft, clip.radii.bottomRight, clip.radii.topRight),
        simd_make_float4(clip.blend[0].x, clip.blend[1].x, clip.blend[2].x, clip.blend[3].x),
        simd_make_float4(clip.blend[0].y, clip.blend[1].y, clip.blend[2].y, clip.blend[3].y),
        {},
        clip.curve == CornerCurve::Continuous ? 1u : 0u,
        uint32_t(clip.maskRegionCount),
        simd_make_float2((float)(clip.scale.width / divisor.x), (float)(clip.scale.height / divisor.y)),
    };
    for (size_t index = 0; index < clip.maskRegionCount; ++index) {
        const auto &region = clip.maskRegions[index];
        data.maskRegions[index] = simd_make_float4((float)region.origin.x, (float)region.origin.y,
            (float)(region.origin.x + region.size.width), (float)(region.origin.y + region.size.height));
    }
    return data;
}

/// The composited clips of a context in shader form (`ipr::RenderContext::compositeClips`).
inline std::vector<shader::RoundedClipData> compositeClipData(const ipr::RenderContext &context) {
    std::vector<shader::RoundedClipData> data;
    data.reserve(context.compositeClips.size());
    for (const auto &clip : context.compositeClips) {
        data.push_back(roundedClipData(clip, simd_make_double2(context.compositeClipScale, context.compositeClipScale)));
    }
    return data;
}

} // namespace ipr::metal
