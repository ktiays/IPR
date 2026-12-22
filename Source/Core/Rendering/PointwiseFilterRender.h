//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RenderContent.h"
#include "Rendering/RenderContentRegion.h"
#include <array>
#include <cstdint>
#include <memory>
#include <variant>

namespace ipr::rendering {

/// `AlphaThresholdFilter`'s pass: the input's alpha at a pixel's four corners against `amount`, painting
/// the premultiplied `color`.
struct AlphaThresholdDraw {
    std::array<float, 4> color{};
    float amount = 0;
};

/// `AlphaSmoothThresholdFilter`'s pass: t = saturate((alpha − start) × inverseRange), an `inverseRange` of zero
/// painting nothing, scales the premultiplied `color` by the gain of t with `amount`.
struct AlphaSmoothThresholdDraw {
    std::array<float, 4> color{};
    float start = 0;
    float inverseRange = 0;
    float amount = 0;
};

/// `OpacityPairFilter`'s pass.
struct OpacityPairDraw {
    float amount = 0;
    float transparentAmount = 0;
};

struct VibrantColorMatrixDraw {
    std::array<std::array<float, 4>, 4> rows{};
    std::array<float, 4> bias{};
    float clampLimit = 0;
    bool preservesHue = false;
    bool hasCoverage = false;
};

/// `DisplacementMapFilter`'s pass: the displacement of a unit map vector in pixels along each axis, the amount
/// in layer points times the render scale and the context mapping's scale on that axis; `hasMap` when the
/// map's region covers pixels.
struct DisplacementMapDraw {
    std::array<float, 2> amount{};
    bool hasMap = false;
};

/// `LuminanceCurveMapFilter`'s pass: the Horner cubic coefficients of `values` and the binary16-rounded
/// `amount`.
struct LuminanceCurveMapDraw {
    std::array<float, 4> coefficients{};
    float amount = 0;
    std::optional<ColorMatrixDraw> colorMatrix;
};

struct ChromaticAberrationDraw {
    std::array<std::array<float, 2>, 3> offsets{};
    std::array<float, 4> bounds{};
    std::array<float, 4> domain{};
    bool extendsEdges = false;
};

/// Luminance color map pass parameters: `addColor` is premultiplied (`{w, w, w, 1}` when
/// `addWhite` is used), `amount` and `overlayOpacity` are floats, and `hasColorMap` indicates
/// that a 1D luminance lookup texture is bound as `secondary`. Without `hasColorMap`, the pass
/// writes cleared transparent pixels.
struct LuminanceColorMapDraw {
    std::array<float, 4> addColor{0.0f, 0.0f, 0.0f, 1.0f};
    float amount = 0.0f;
    float overlayOpacity = 0.0f;
    bool hasColorMap = false;
};

/// One pointwise filter's pass as a backend executes it: a draw over the context's drawable into a new pooled
/// surface in the frame's intermediate format, reading the input (and the coverage or map) through their
/// regions.
struct PointwiseFilterDraw {
    std::variant<
        AlphaThresholdDraw,
        AlphaSmoothThresholdDraw,
        OpacityPairDraw,
        VibrantColorMatrixDraw,
        DisplacementMapDraw,
        LuminanceCurveMapDraw,
        ChromaticAberrationDraw,
        LuminanceColorMapDraw>
        values;
    std::shared_ptr<RenderContent> input;
    RenderContentRegion inputRegion;
    /// The vibrant matrix's coverage or the displacement's map, when the frame drew one; its region is
    /// zero otherwise.
    std::shared_ptr<RenderContent> secondary;
    RenderContentRegion secondaryRegion;
    /// The input is sampled through its mip levels (a mipmapped input read by a pass that allows it).
    bool mipmappedSampling = false;

    /// Whether the filter's result outside the requested output extent is transparent black.
    bool hasClearPadding(const SurfaceDescription &output) const;
};

/// One pointwise filter draw placed in a shared pooled atlas surface: `draw`'s input and secondary
/// regions are already offset by `(viewport[0], viewport[1])` into the atlas's texel coordinates.
struct BatchedPointwiseDraw {
    PointwiseFilterDraw draw;
    std::array<uint32_t, 4> viewport{};
};

/// The pointwise filters a backend executes as a `PointwiseFilterDraw`.
enum class PointwiseFilterKind : uint8_t {
    alphaThreshold,
    alphaSmoothThreshold,
    opacityPair,
    vibrantColorMatrix,
    displacementMap,
    luminanceCurveMap,
    chromaticAberration,
    luminanceColorMap,
};

inline constexpr size_t kPointwiseFilterKindCount = 8;

} // namespace ipr::rendering
