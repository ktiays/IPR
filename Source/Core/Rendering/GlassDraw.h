//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/BackdropGroup.h"
#include "Rendering/GlassBackgroundRender.h"
#include "Rendering/GlassForegroundRender.h"
#include "Rendering/RenderContentRegion.h"
#include "Rendering/SDFField.h"
#include "Rendering/VariableBlurRender.h"
#include "Scene/GlassBackgroundInputs.h"
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>

namespace ipr::rendering {

/// The radii a glass background's blur chain is built for, in points: its blur radius times the smallest and the largest of its four widths,
/// widened by the bleed's blur radius while the bleed opacity is positive, by the shadow's blur radius while
/// the shadow vibrancy contribution is, and by the fill's radius while any fill opacity is. A backdrop group
/// folds its members' radii into the smallest and the largest.
struct GlassBlurRadii {
    double smallest = std::numeric_limits<double>::max();
    double largest = 0;
    /// The glass draws a blur fill: a chain's alignment exponent is capped one lower.
    bool fill = false;
};

GlassBlurRadii glassBlurRadii(const GlassBackgroundInputs &inputs);

/// Where a glass draw reads and what it covers, as the glass fragments take it (every backend's
/// `GlassDrawUniforms`).
struct GlassDrawGeometry {
    /// The inline element (SDF shape) or the field surface's region (texture shape).
    SDFFieldRead field;
    /// Normalized source texture coordinates: pixel * xy + zw.
    std::array<float, 4> sourceMap{};
    std::array<float, 4> sourceTextureMap{};
    /// The source's valid texels, normalised (min, max): reads are kept within them.
    std::array<float, 4> sourceClamp{};
    /// Normalized shape texture coordinates: pixel * xy + zw, and its valid texels.
    std::array<float, 4> shapeMap{};
    std::array<float, 4> shapeClamp{};
    /// The texture path's quad in target pixels (min, max).
    std::array<float, 4> quad{};
    /// Nine-part SDF geometry in centered element coordinates: main half-extent (including grow),
    /// inner corner-cell boundaries, outer shadow/ring quad, and whether per-corner radii are used.
    std::array<float, 2> partHalfExtent{};
    std::array<float, 2> partInner{};
    std::array<float, 4> outerRect{};
    int32_t perCorner = 0;
    int32_t nineParts = 0;
    int32_t drawsCenter = 0;
    int32_t outerParts = 0;
    float edrScale = 1;
};

struct SDFBoundsArguments {
    double grow = 0;
    double shadowOutset = 0;
    double shadowOffsetX = 0;
    double shadowOffsetY = 0;
    double ringOutset = 0;
    double ringOffsetX = 0;
    double ringOffsetY = 0;
};

void emitSDFBounds(
    const SDFElement &element,
    const SDFPadding &padding,
    const SDFBoundsArguments &arguments,
    GlassDrawGeometry &geometry
);

/// Backend execution description for a glass background filter draw: the source is a
/// blur chain (the backdrop group's, or one the backend builds of the input) or the input itself, the shape
/// an inline element or a field surface. The output is a new pooled surface of the context's drawable size
/// in the frame's intermediate format, transparent where nothing is drawn.
struct GlassBackgroundFilterDraw {
    /// Prepared optical shader parameters and SDF geometry extents (`glassBackgroundRender`).
    GlassBackgroundDraw glass;
    /// True when drawing an inline SDF element rather than sampling a shape surface.
    bool sdf = false;
    GlassDrawGeometry geometry;
    /// The backdrop the glass reads; its surface is the source when no chain is read.
    std::shared_ptr<RenderContent> input;
    /// The shape's field; its surface is bound for a shape surface.
    std::shared_ptr<RenderContent> shape;
    /// The backdrop group's chain, when the input is its buffer's output.
    const BackdropChain *groupChain = nullptr;
    /// The chain the backend builds of the input, laid out in the input's region at `chainRenderScale` pixels
    /// per point, and returned to the pool after the draw.
    std::optional<VariableBlurChain> chain;
    double chainRenderScale = 1;
};

/// Backend execution description for a glass foreground filter draw (refraction and spectral
/// dispersion using either a shape surface or an inline SDF element), writing into a pooled
/// surface of the context's drawable size in the frame's intermediate format.
struct GlassForegroundFilterDraw {
    GlassForegroundParams params;
    bool sdf = false;
    GlassDrawGeometry geometry;
    std::shared_ptr<RenderContent> input;
    std::shared_ptr<RenderContent> shape;
};

} // namespace ipr::rendering
