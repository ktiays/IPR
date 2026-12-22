//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RenderContentGeometry.h"
#include "Rendering/RenderContentRegion.h"
#include "Rendering/RenderContext.h"
#include "Rendering/SDFField.h"
#include "Rendering/TextureDescriptor.h"
#include "Scene/SDFEffect.h"
#include <array>
#include <cstdint>
#include <variant>
#include <vector>

namespace ipr {
class Layer;
class SDFLayer;
}

namespace ipr::rendering {

/// A vertex of an element's draw into a field surface: its position in the surface's pixels and the element's
/// centred point × s there.
struct SDFElementVertex {
    std::array<float, 2> position{};
    std::array<float, 2> coordinate{};

    bool operator==(const SDFElementVertex &) const = default;
};

/// One element drawn into a field surface: its triangles and the values its image function reads.
struct SDFElementDraw {
    /// How the draw combines with the field drawn before it; a union or a subtraction reads it.
    SDFElementBlend blendMode = SDFElementBlend::Write;
    /// Triangles drawn with the element's corner function: the whole quad, or the nine-part corner cells.
    std::vector<SDFElementVertex> vertices;
    /// The nine-part edges and, when drawn, the centre, drawn after them with the box function.
    std::vector<SDFElementVertex> boxVertices;
    /// Radii by quadrant of the centred point ((+x, +y), (−x, +y), (+x, −y), (−x, −y)), negative for a
    /// continuous curve; the gradient matrix s·T⁻¹; half size × s; the small-size blend toward a circular
    /// corner per axis; the ovalization; whether the radii differ.
    std::array<float, 4> radii{};
    std::array<float, 4> gradientMatrix{};
    std::array<float, 2> halfSize{};
    std::array<float, 2> cornerBlend{};
    float ovalization = 0;
    bool perCorner = false;
    /// Smooth-union width, floored at 0.0001.
    float smoothness = 0;
    /// The attachment's size in pixels, the viewport.
    std::array<float, 2> targetSize{};

    bool operator==(const SDFElementDraw &) const = default;
};

/// A field's draw into an RGBA16Float surface cleared to (0, 0, 0, 0): its elements in drawing order, each draw limited to the attachment's initialised extent.
struct SDFFieldDraw {
    /// The elements that cover any pixel.
    std::vector<SDFElementDraw> elements;
    /// The attachment's initialised extent from its origin (`sdfFieldRenderExtent`), the draws' scissor.
    uint32_t scissorWidth = 0;
    uint32_t scissorHeight = 0;
    /// The pixels the field covers (the context's drawable), for the frame metrics.
    uint32_t pixelWidth = 0;
    uint32_t pixelHeight = 0;
    /// The SDF layer the draws are attributed to.
    const Layer *layer = nullptr;
};

/// One element draw within a non-programmable-blending field pass (`sdfFieldPassBatches`).
struct SDFFieldElementStep {
    size_t elementIndex = 0;
    /// False when the element writes directly into untouched pixels (`Write` fragment);
    /// true when it reads the prior field from the pass's copy texture (`Union` or `Subtraction`).
    bool readsCopy = false;
};

/// One render pass over a field surface for backends without framebuffer fetch (WebGPU, Vulkan).
/// When `needsCopy` is set, the backend copies each rect in `copyRects` from the field target into
/// a scratch copy surface at the same coordinates before opening a load/store pass for `steps`.
struct SDFFieldPassBatch {
    bool needsCopy = false;
    std::vector<PixelBounds> copyRects;
    std::vector<SDFFieldElementStep> steps;
};

/// Partitions `draw.elements` into minimal render passes for backends that sample a copy texture
/// for `Union`/`Subtraction`: non-overlapping `Union` elements write directly in the current pass,
/// mutually non-overlapping overlapping elements share one copy+load pass, and copies cover only
/// the clamped pixel bounds of reading elements.
std::vector<SDFFieldPassBatch> sdfFieldPassBatches(const SDFFieldDraw &draw);

SDFFieldDraw sdfFieldDraw(
    const SDFField &field,
    const SDFLayer &layer,
    const RenderContext &context,
    size_t attachmentWidth,
    size_t attachmentHeight
);

/// The glass displacement: (height, curvature, effect offset, mask offset)
/// and the rotation (cos, sin) of its angle.
struct SDFGlassDisplacementDraw {
    std::array<float, 4> parameters{};
    std::array<float, 2> rotation{};
};

/// One draw of the key-fill highlight: two lights, each
/// (height, cosine of its spread, tone gamma, 0), their directions and premultiplied colours.
struct SDFKeyFillHighlightDraw {
    std::array<float, 4> first{};
    std::array<float, 4> second{};
    std::array<float, 2> firstDirection{};
    std::array<float, 2> secondDirection{};
    std::array<float, 4> firstColor{};
    std::array<float, 4> secondColor{};
    float curvature = 0;
    float effectOffset = 0;
    bool normalizesDistance = false;
};

/// Key-fill highlight with its diffuse lobes combined in one draw for opposite key and fill directions.
struct SDFDiffuseKeyFillHighlightDraw {
    std::array<float, 4> key{};
    std::array<float, 4> fill{};
    std::array<float, 4> diffuseKey{};
    std::array<float, 4> diffuseFill{};
    std::array<float, 4> keyColor{};
    std::array<float, 4> fillColor{};
    std::array<float, 2> keyDirection{};
    float curvature = 0;
    float effectOffset = 0;
    bool normalizesDistance = false;
};

/// The visualization: contour frequency and effect offset.
struct SDFVisualizationDraw {
    float frequency = 0;
    float effectOffset = 0;
};

using SDFEffectOperation =
    std::variant<SDFGlassDisplacementDraw, SDFKeyFillHighlightDraw, SDFDiffuseKeyFillHighlightDraw, SDFVisualizationDraw>;

/// An SDF layer's effect as a backend executes it: full-screen draws reading the distance field,
/// each with the field read first in its uniforms.
struct SDFEffectDraws {
    std::vector<SDFEffectOperation> operations;
    /// How the draws read the field.
    SDFFieldRead field;
    /// The surface's format: RGBA16Float for the glass displacement and for key-fill light on a floating-point
    /// or extended-range destination, the frame's intermediate format otherwise.
    PixelFormat format = PixelFormat::Invalid;
    /// The draws blend premultiplied source-over (the key-fill highlight's second draw over its first) rather
    /// than replace.
    bool blends = false;
    /// The SDF layer the draws are attributed to.
    const Layer *layer = nullptr;
};

/// `effect`'s draws reading `field` for a destination of
/// `precision`; `copiesDraws` keeps them from blending (an effect retained for its opacity).
SDFEffectDraws sdfEffectDraws(
    const SDFEffectContent &effect,
    const SDFFieldRead &field,
    DestinationPrecision precision,
    bool copiesDraws
);

} // namespace ipr::rendering
