//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RenderContent.h"
#include <array>
#include <cstdint>

namespace ipr::rendering {

/// The region a pass reads of a content: its frame in target pixels and its source rects in the surface's
/// texels and normalised, as every backend's passes carry them.
struct RenderContentRegion {
    std::array<float, 2> frameMinPx{};
    std::array<float, 2> frameMaxPx{};
    /// The source texel rect mapped onto the frame (minX, minY, maxX, maxY).
    std::array<float, 4> atlasRectPx{};
    /// The initialised source texels (minX, minY, maxX, maxY; max exclusive), rounded to whole texels.
    std::array<float, 4> sampleRectPx{};
    /// The same two rects normalised to [0, 1].
    std::array<float, 4> atlasRect{};
    std::array<float, 4> sampleRect{};
    double sourcePixelWidth = 0;
    double sourcePixelHeight = 0;
    double framePixelWidth = 0;
    double framePixelHeight = 0;
    /// Frame pixels per source texel on each axis; zero for a content of no texel.
    double scaleX = 0;
    double scaleY = 0;
};

/// The region `content` covers at `renderScale` target pixels per point.
RenderContentRegion renderContentRegion(const RenderContent &content, double renderScale);

/// How a pass reads a content as a field (`RenderContentKind::Field`): the surface's region mapped onto the
/// frame, or the inlined element (`sdfElement`) mapped through its frame.
struct SDFFieldRead {
    std::array<float, 4> atlasRectPx{};
    std::array<float, 4> sampleRectPx{};
    std::array<float, 2> frameMin{};
    std::array<float, 2> frameMax{};
    /// Pass pixel p to the element's centred point × s: elementMatrix × p + elementOffset.
    std::array<float, 4> elementMatrix{};
    std::array<float, 2> elementOffset{};
    std::array<float, 2> halfSize{};
    std::array<float, 4> radii{};
    std::array<float, 4> gradientMatrix{};
    std::array<float, 2> blend{};
    float ovalization = 0;
    int32_t perCorner = 0;
    int32_t inlined = 0;
    /// Zero when the reader has no field: every texel reads (0, 0, 0, 0).
    int32_t present = 0;
};

/// `content` read as a field at `renderScale`; not present for a content that is not a ready, non-empty
/// field or an inlined element of no extent.
SDFFieldRead sdfFieldRead(const RenderContent &content, double renderScale);

} // namespace ipr::rendering
