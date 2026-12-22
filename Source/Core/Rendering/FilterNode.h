//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FilterChain.h"
#include "Scene/Layer.h"
#include <array>
#include <cstdint>
#include <optional>

namespace ipr::rendering {

enum class BlendFunction : uint8_t {
    Clear = 0,
    Copy = 1,
    SourceOver = 2,
    SourceIn = 3,
    SourceOut = 4,
    DestinationIn = 5,
    DestinationOut = 6,
    DestinationAtop = 7,
    Plus = 8,
    Subtract = 9,
    /// Product of source and destination color channels.
    Multiply = 10,
};

BlendFunction blendFunction(CompositingMode mode);

bool needsTransparentSource(BlendFunction operation);

/// `needsTransparentSource` of `mode`'s blend function.
bool needsTransparentSource(CompositingMode mode);

/// A filter chain node with its compositing operation and clip state.
struct FilterNode {
    const FilterChainNode *node = nullptr;
    /// Blend operation applied on the chain's last node.
    BlendFunction operation = BlendFunction::SourceOver;
    /// Whether the draw state carries non-rectilinear clip planes (handled via projection in IPR).
    bool clipPlanes = false;

    bool needsSurface() const;

    Rect computeDod(const Rect &input, const Layer &layer) const;

    Rect propagateRoi(const Rect &request, const Layer &layer, double pixel) const;
};

std::optional<Rect> gaussianBlurBounds(const Filter &blur, const Layer &layer);

/// Operations selected by the compositor for a color matrix draw.
enum class ColorOperation : uint8_t {
    /// Multiply the sampled color by the draw color (diagonal matrix).
    Modulate = 0,
    /// 3x3 linear RGB transform; preserves alpha.
    Matrix3x3 = 1,
    /// 3x3 RGB transform with premultiplied bias (`rgb' = M * rgb + alpha * bias`); preserves alpha.
    Matrix3x3Bias = 2,
    /// 3x3 RGB transform with bias followed by uniform alpha scaling through the draw color.
    Matrix3x3BiasAlphaScale = 3,
    /// Full 4x4 affine transform on unpremultiplied color, saturating alpha and re-premultiplying RGB.
    Matrix4x4Bias = 4,
    /// Full 4x4 affine transform on premultiplied color, saturating alpha.
    Matrix4x4BiasPremultiplied = 5,
};

/// One color-matrix draw: its operation, the matrix as five columns (red, green, blue and alpha
/// coefficients, then the bias; each column the four output channels), and the draw color the draw
/// multiplies its result by.
struct ColorMatrixDraw {
    ColorOperation operation = ColorOperation::Modulate;
    std::array<std::array<float, 4>, 5> columns{};
    /// Premultiplied draw color (identity when the matrix does not fold into a separate color scale).
    std::array<float, 4> color{1, 1, 1, 1};

    bool operator==(const ColorMatrixDraw &) const = default;
};

ColorMatrixDraw colorMatrixFunction(const ColorMatrix &matrix, bool opaque, ColorMatrixMode mode);

ColorMatrixDraw emitColorMatrix(const ColorMatrix &matrix, ColorMatrixMode mode, const std::array<float, 4> &color,
    bool opaque);

} // namespace ipr::rendering
