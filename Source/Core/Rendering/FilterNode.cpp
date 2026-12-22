//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FilterNode.h"
#include "Rendering/RectGeometry.h"
#include "Scene/AlphaSmoothThresholdFilter.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/BlurFilter.h"
#include "Scene/ChromaticAberrationFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/LuminanceColorMapFilter.h"
#include "Scene/VariableBlurFilter.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace ipr::rendering {
namespace {

bool drawsUnderOperation(BlendFunction operation) {
    switch (operation) {
        case BlendFunction::Clear:
        case BlendFunction::Plus:
            return false;
        case BlendFunction::Copy:
        case BlendFunction::SourceOver:
        case BlendFunction::SourceIn:
        case BlendFunction::SourceOut:
        case BlendFunction::DestinationIn:
        case BlendFunction::DestinationOut:
        case BlendFunction::DestinationAtop:
        case BlendFunction::Subtract:
        case BlendFunction::Multiply:
            return true;
    }
    return false;
}

bool isUnplaced(const Rect &rect) {
    return std::isinf(rect.origin.x) || std::isinf(rect.origin.y);
}

/// `rect` within `bounds`; an empty rectangle at `rect`'s origin when they share no area.
Rect within(const Rect &rect, const Rect &bounds) {
    if (isUnplaced(rect)) {
        return rect;
    }
    const auto overlap = intersection(rect, bounds);
    return overlap ? *overlap : Rect{rect.origin.x, rect.origin.y, 0, 0};
}

Rect grown(const Rect &rect, double dx, double dy) {
    if (isUnplaced(rect)) {
        return rect;
    }
    const Rect value = standardized(rect);
    return {value.origin.x - dx, value.origin.y - dy, value.size.width + 2 * dx, value.size.height + 2 * dy};
}

} // namespace

BlendFunction blendFunction(CompositingMode mode) {
    switch (mode) {
    case CompositingMode::SourceOver:
        return BlendFunction::SourceOver;
    case CompositingMode::DestinationOut:
        return BlendFunction::DestinationOut;
    case CompositingMode::DestinationIn:
        return BlendFunction::DestinationIn;
    case CompositingMode::Multiply:
        return BlendFunction::Multiply;
    }
    return BlendFunction::SourceOver;
}

bool needsTransparentSource(BlendFunction operation) {
    switch (operation) {
        case BlendFunction::Clear:
        case BlendFunction::Copy:
        case BlendFunction::SourceIn:
        case BlendFunction::SourceOut:
        case BlendFunction::DestinationIn:
        case BlendFunction::DestinationAtop:
        case BlendFunction::Subtract:
        case BlendFunction::Multiply:
            return true;
        case BlendFunction::SourceOver:
        case BlendFunction::DestinationOut:
        case BlendFunction::Plus:
            return false;
    }
    return false;
}

bool needsTransparentSource(CompositingMode mode) {
    return needsTransparentSource(blendFunction(mode));
}

std::optional<Rect> gaussianBlurBounds(const Filter &filter, const Layer &layer) {
    const auto *blur = dynamic_cast<const BlurFilter *>(&filter);
    if (!blur) {
        return std::nullopt;
    }
    if (const auto bounds = blur->inputBounds()) {
        return standardized(*bounds);
    }
    if (blur->hardEdges() || blur->normalizesEdges()) {
        return standardized(layer.bounds());
    }
    return std::nullopt;
}

bool FilterNode::needsSurface() const {
    if (needsTransparentSource(operation)) {
        return true;
    }
    if (!node || !node->filter) {
        return !(node && node->colorMatrix);
    }
    const Filter &filter = *node->filter;
    if (dynamic_cast<const BlurFilter *>(&filter) || dynamic_cast<const VariableBlurFilter *>(&filter) ||
        dynamic_cast<const GlassBackgroundFilter *>(&filter) || dynamic_cast<const GlassForegroundFilter *>(&filter)) {
        return clipPlanes;
    }
    if (dynamic_cast<const DisplacementMapFilter *>(&filter)) {
        return clipPlanes || !drawsUnderOperation(operation);
    }
    if (dynamic_cast<const ChromaticAberrationFilter *>(&filter)) {
        return clipPlanes;
    }
    if (dynamic_cast<const AlphaThresholdFilter *>(&filter) || dynamic_cast<const AlphaSmoothThresholdFilter *>(&filter) ||
        dynamic_cast<const LuminanceColorMapFilter *>(&filter)) {
        return !drawsUnderOperation(operation);
    }
    return false;
}

Rect FilterNode::computeDod(const Rect &input, const Layer &layer) const {
    if (!node || !node->filter) {
        return input;
    }
    const Filter &filter = *node->filter;
    if (dynamic_cast<const BlurFilter *>(&filter)) {
        Rect domain = filter.outputBounds(input);
        if (const auto bounds = gaussianBlurBounds(filter, layer)) {
            domain = within(domain, *bounds);
        }
        return domain;
    }
    return filter.outputBounds(input);
}

Rect FilterNode::propagateRoi(const Rect &request, const Layer &layer, double pixel) const {
    if (!node) {
        return request;
    }
    if (!node->filter) {
        return node->colorMatrix ? request : Rect{};
    }
    const Filter &filter = *node->filter;
    if (dynamic_cast<const BlurFilter *>(&filter)) {
        Rect region = request;
        if (const auto bounds = gaussianBlurBounds(filter, layer)) {
            region = within(region, *bounds);
        }
        const double outset = filter.regionOfInterestOutset();
        return grown(region, outset, outset);
    }
    if (dynamic_cast<const AlphaThresholdFilter *>(&filter)) {
        return grown(request, pixel, pixel);
    }
    if (const auto *aberration = dynamic_cast<const ChromaticAberrationFilter *>(&filter)) {
        return aberration->regionOfInterest(request);
    }
    const double outset = filter.regionOfInterestOutset();
    return outset > 0 ? grown(request, outset, outset) : request;
}

ColorMatrixDraw colorMatrixFunction(const ColorMatrix &matrix, bool opaque, ColorMatrixMode mode) {
    ColorMatrixDraw draw;
    const auto in01 = [](float value) { return value >= 0 && value <= 1; };
    if (matrix.isDiagonal() && in01(matrix.m11) && in01(matrix.m22) && in01(matrix.m33) && in01(matrix.m44)) {
        draw.operation = ColorOperation::Modulate;
        draw.color = {matrix.m44 * matrix.m11, matrix.m22 * matrix.m44, matrix.m33 * matrix.m44, matrix.m44};
        return draw;
    }
    draw.columns = {{{matrix.m11, matrix.m21, matrix.m31, matrix.m41}, {matrix.m12, matrix.m22, matrix.m32, matrix.m42},
        {matrix.m13, matrix.m23, matrix.m33, matrix.m43}, {matrix.m14, matrix.m24, matrix.m34, matrix.m44},
        {matrix.m15, matrix.m25, matrix.m35, matrix.m45}}};
    const bool alphaScale = matrix.isAlphaScale();
    if (matrix.isAlphaIdentity() || alphaScale || (opaque && matrix.isOpaqueIdentity())) {
        if (matrix.m15 == 0 && matrix.m25 == 0 && matrix.m35 == 0 && matrix.m45 == 0 && matrix.m44 == 1) {
            draw.operation = ColorOperation::Matrix3x3;
        } else if (alphaScale) {
            draw.operation = ColorOperation::Matrix3x3BiasAlphaScale;
            const float alpha = matrix.m44;
            draw.color = {alpha, alpha, alpha, alpha};
        } else {
            draw.operation = ColorOperation::Matrix3x3Bias;
        }
        return draw;
    }
    draw.operation =
        mode == ColorMatrixMode::Unpremultiplied ? ColorOperation::Matrix4x4Bias : ColorOperation::Matrix4x4BiasPremultiplied;
    return draw;
}

ColorMatrixDraw emitColorMatrix(const ColorMatrix &matrix, ColorMatrixMode mode, const std::array<float, 4> &color,
    bool opaque) {
    if (color == std::array<float, 4>{1, 1, 1, 1}) {
        return colorMatrixFunction(matrix, opaque, mode);
    }
    const float reciprocal = color[3] > 0 ? 1.0f / color[3] : 0.0f;
    const float red = reciprocal * color[0];
    const float green = color[1] * reciprocal;
    const float blue = color[2] * reciprocal;
    auto entries = std::bit_cast<std::array<float, 20>>(matrix);
    const float factors[4] = {red, green, blue, color[3]};
    for (size_t row = 0; row < 4; ++row) {
        for (size_t column = 0; column < 5; ++column) {
            entries[5 * row + column] *= factors[row];
        }
    }
    return colorMatrixFunction(std::bit_cast<ColorMatrix>(entries), opaque, mode);
}

} // namespace ipr::rendering
