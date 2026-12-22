//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/PointwiseFilterRender.h"
#include "Rendering/FilterChain.h"
#include "Rendering/FrameBuilder.h"
#include "Scene/AlphaSmoothThresholdFilter.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/ChromaticAberrationFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/LuminanceColorMapFilter.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include <algorithm>
#include <cmath>

namespace ipr::rendering {

namespace {

bool isColorInput(const std::shared_ptr<RenderContent> &input) {
    return input && input->surface && input->encoding.kind == RenderContentKind::Color;
}

std::array<float, 4> premultiplied(Color color) {
    return {color.red * color.alpha, color.green * color.alpha, color.blue * color.alpha, color.alpha};
}

/// The input's region at the context's scale; none when it covers no pixel, which draws nothing.
std::optional<RenderContentRegion> inputRegion(const RenderContent &input, const RenderContext &context) {
    const auto region = renderContentRegion(input, context.renderScale);
    if (!(region.framePixelWidth > 0) || !(region.framePixelHeight > 0)) {
        return std::nullopt;
    }
    return region;
}

/// The vibrant matrix's draw over `inputs`; none on failure or when its input covers no pixel.
std::optional<PointwiseFilterDraw> vibrantDraw(
    const VibrantColorMatrixFilter &filter,
    const FilterInputs &inputs,
    const RenderContext &context,
    DiagnosticGate &diagnostics
) {
    const std::shared_ptr<RenderContent> &coverage = inputs.coverage;
    if (coverage && (!coverage->surface || coverage->encoding.kind != RenderContentKind::Color)) {
        diagnostics.report(DiagnosticLevel::Error, "VibrantColorMatrixFilter", "requires color coverage");
        return std::nullopt;
    }
    const auto region = inputRegion(*inputs.result, context);
    if (!region) {
        return std::nullopt;
    }
    PointwiseFilterDraw draw;
    draw.input = inputs.result;
    draw.inputRegion = *region;
    const ColorMatrix matrix = filter.colorMatrix();
    VibrantColorMatrixDraw values;
    values.rows = {{
        {matrix.m11, matrix.m12, matrix.m13, matrix.m14},
        {matrix.m21, matrix.m22, matrix.m23, matrix.m24},
        {matrix.m31, matrix.m32, matrix.m33, matrix.m34},
        {matrix.m41, matrix.m42, matrix.m43, matrix.m44},
    }};
    values.bias = {matrix.m15, matrix.m25, matrix.m35, matrix.m45};
    values.clampLimit = (float)filter.clampLimit();
    values.preservesHue = filter.preservesHue();
    // A layer drawing over its coverage: the coverage's alpha is `s.a`. A layer whose subtree drew
    // nothing this frame covers nothing: the coverage region stays zero.
    values.hasCoverage = coverage != nullptr;
    if (coverage) {
        draw.secondary = coverage;
        draw.secondaryRegion = renderContentRegion(*coverage, context.renderScale);
    }
    draw.values = values;
    return draw;
}

std::array<float, 4> curveHornerCoefficients(const std::array<double, 4> &values) {
    const float p0 = static_cast<float>(values[0]);
    const float p1 = static_cast<float>(values[1]);
    const float p2 = static_cast<float>(values[2]);
    const float p3 = static_cast<float>(values[3]);
    return {
        std::fma(p1 - p2, 3.0f, p3 - p0),
        ((p0 - (p1 + p1)) + p2) * 3.0f,
        (p1 - p0) * 3.0f,
        p0,
    };
}

} // namespace

bool PointwiseFilterDraw::hasClearPadding(const SurfaceDescription &output) const {
    const auto *curve = std::get_if<LuminanceCurveMapDraw>(&values);
    if (!curve || !curve->colorMatrix) {
        return false;
    }
    const auto operation = curve->colorMatrix->operation;
    const bool preservesZero =
        operation == ColorOperation::Modulate || operation == ColorOperation::Matrix3x3 ||
        operation == ColorOperation::Matrix3x3Bias || operation == ColorOperation::Matrix3x3BiasAlphaScale;
    // These operations scale any RGB bias by alpha. Beyond the local input frame the sample is zero.
    // The first padding pixel center must be outside, including when the requested extent was rounded.
    return preservesZero && inputRegion.frameMinPx == std::array<float, 2>{0, 0} &&
           inputRegion.frameMaxPx[0] > 0 && inputRegion.frameMaxPx[0] <= output.requestedWidth + 0.5 &&
           inputRegion.frameMaxPx[1] > 0 && inputRegion.frameMaxPx[1] <= output.requestedHeight + 0.5;
}

std::optional<PointwiseFilterKind> pointwiseFilterKind(const Filter &filter) {
    if (dynamic_cast<const AlphaThresholdFilter *>(&filter)) {
        return PointwiseFilterKind::alphaThreshold;
    }
    if (dynamic_cast<const AlphaSmoothThresholdFilter *>(&filter)) {
        return PointwiseFilterKind::alphaSmoothThreshold;
    }
    if (dynamic_cast<const OpacityPairFilter *>(&filter)) {
        return PointwiseFilterKind::opacityPair;
    }
    if (dynamic_cast<const VibrantColorMatrixFilter *>(&filter)) {
        return PointwiseFilterKind::vibrantColorMatrix;
    }
    if (dynamic_cast<const DisplacementMapFilter *>(&filter)) {
        return PointwiseFilterKind::displacementMap;
    }
    if (dynamic_cast<const LuminanceCurveMapFilter *>(&filter)) {
        return PointwiseFilterKind::luminanceCurveMap;
    }
    if (dynamic_cast<const ChromaticAberrationFilter *>(&filter)) {
        return PointwiseFilterKind::chromaticAberration;
    }
    if (dynamic_cast<const LuminanceColorMapFilter *>(&filter)) {
        return PointwiseFilterKind::luminanceColorMap;
    }
    return std::nullopt;
}

std::optional<FilterOutput> drawPointwiseFilter(
    const Filter &filter,
    const FilterInputs &inputs,
    FilterChainBackend &backend,
    DiagnosticGate &diagnostics,
    const FilterChainNode *followingMatrix
) {
    const auto kind = pointwiseFilterKind(filter);
    if (!kind) {
        return std::nullopt;
    }
    const RenderContext &context = backend.context();
    const auto &input = inputs.result;
    std::optional<PointwiseFilterDraw> draw;
    switch (*kind) {
        case PointwiseFilterKind::alphaThreshold: {
            const auto &threshold = static_cast<const AlphaThresholdFilter &>(filter);
            if (!isColorInput(input)) {
                diagnostics.report(DiagnosticLevel::Error, "AlphaThresholdFilter", "requires a color input");
                return std::nullopt;
            }
            const auto region = inputRegion(*input, context);
            if (!region) {
                return std::nullopt;
            }
            draw.emplace();
            draw->values = AlphaThresholdDraw{premultiplied(threshold.color()), (float)threshold.amount()};
            draw->inputRegion = *region;
            break;
        }
        case PointwiseFilterKind::alphaSmoothThreshold: {
            const auto &smooth = static_cast<const AlphaSmoothThresholdFilter &>(filter);
            if (!isColorInput(input)) {
                diagnostics.report(DiagnosticLevel::Error, "AlphaSmoothThresholdFilter", "requires a color input");
                return std::nullopt;
            }
            const auto region = inputRegion(*input, context);
            if (!region) {
                return std::nullopt;
            }
            const double range = smooth.end() - smooth.start();
            draw.emplace();
            draw->values = AlphaSmoothThresholdDraw{
                premultiplied(smooth.color()),
                (float)smooth.start(),
                range == 0 ? 0.f : (float)(1.0 / range),
                (float)smooth.amount(),
            };
            draw->inputRegion = *region;
            draw->mipmappedSampling = input->mipmapped;
            break;
        }
        case PointwiseFilterKind::opacityPair: {
            const auto &pair = static_cast<const OpacityPairFilter &>(filter);
            const float amount = static_cast<float>(pair.amount());
            if (!isColorInput(input)) {
                diagnostics.report(DiagnosticLevel::Error, "OpacityPairFilter", "requires a color input");
                return std::nullopt;
            }
            // An amount of zero passes the input through.
            if (amount == 0) {
                diagnostics.reset();
                return FilterOutput{input->surface, input->encoding};
            }
            const auto region = inputRegion(*input, context);
            if (!region) {
                return std::nullopt;
            }
            draw.emplace();
            draw->values = OpacityPairDraw{amount, OpacityPairFilter::kTransparentAmount};
            draw->inputRegion = *region;
            draw->mipmappedSampling = input->mipmapped;
            break;
        }
        case PointwiseFilterKind::vibrantColorMatrix: {
            const auto &vibrant = static_cast<const VibrantColorMatrixFilter &>(filter);
            if (!isColorInput(input)) {
                diagnostics.report(DiagnosticLevel::Error, "VibrantColorMatrixFilter", "requires a color input");
                return std::nullopt;
            }
            // Valid premultiplied SDR input is unchanged.
            const PixelFormat format = input->surface->description().format;
            if (!inputs.coverage && vibrant.preservesSDRInput() &&
                (format == PixelFormat::BGRA8Unorm || format == PixelFormat::RGBA16Unorm)) {
                diagnostics.reset();
                return FilterOutput{input->surface, input->encoding};
            }
            draw = vibrantDraw(vibrant, inputs, context, diagnostics);
            if (!draw) {
                return std::nullopt;
            }
            break;
        }
        case PointwiseFilterKind::displacementMap: {
            const auto &displacement = static_cast<const DisplacementMapFilter &>(filter);
            if (!displacement.map() || !isColorInput(input)) {
                diagnostics.report(DiagnosticLevel::Error, "DisplacementMapFilter", "requires a color input and a bound map layer");
                return std::nullopt;
            }
            const auto map = inputs.sourceForLayer(displacement.map());
            if (map && (!map->surface || map->encoding.kind != RenderContentKind::Color)) {
                diagnostics.report(DiagnosticLevel::Error, "DisplacementMapFilter", "map must produce color data, not a distance field");
                return std::nullopt;
            }
            const auto region = inputRegion(*input, context);
            if (!region) {
                return std::nullopt;
            }
            // The map's vectors are in the layer's space; under an axis-aligned scale
            // a displacement spans the scale times as many pixels along each axis.
            DisplacementMapDraw values;
            values.amount = {
                (float)(displacement.amount() * context.renderScale * context.mapping.scaleX),
                (float)(displacement.amount() * context.renderScale * context.mapping.scaleY),
            };
            if (!std::isfinite(values.amount[0]) || !std::isfinite(values.amount[1])) {
                diagnostics.report(DiagnosticLevel::Error, "DisplacementMapFilter", "amount exceeds the GPU numeric range");
                return std::nullopt;
            }
            draw.emplace();
            draw->inputRegion = *region;
            if (map) {
                draw->secondary = map;
                draw->secondaryRegion = renderContentRegion(*map, context.renderScale);
                values.hasMap = draw->secondaryRegion.framePixelWidth > 0 && draw->secondaryRegion.framePixelHeight > 0;
            }
            draw->values = values;
            break;
        }
        case PointwiseFilterKind::luminanceCurveMap: {
            const auto &curve = static_cast<const LuminanceCurveMapFilter &>(filter);
            if (!isColorInput(input)) {
                diagnostics.report(DiagnosticLevel::Error, "LuminanceCurveMapFilter", "requires a color input");
                return std::nullopt;
            }
            const float amount = static_cast<float>(curve.amount());
            if (amount == 0.0f) {
                diagnostics.reset();
                return FilterOutput{input->surface, input->encoding};
            }
            const auto region = inputRegion(*input, context);
            if (!region) {
                return std::nullopt;
            }
            draw.emplace();
            LuminanceCurveMapDraw values{
                curveHornerCoefficients(curve.values()),
                amount,
                followingMatrix
                    ? std::optional{emitColorMatrix(
                          *followingMatrix->colorMatrix, followingMatrix->colorMatrixMode, {1, 1, 1, 1}, false
                      )}
                    : std::nullopt,
            };
            draw->values = values;
            draw->inputRegion = *region;
            draw->mipmappedSampling = input->mipmapped;
            break;
        }
        case PointwiseFilterKind::chromaticAberration: {
            const auto &aberration = static_cast<const ChromaticAberrationFilter &>(filter);
            if (!isColorInput(input)) {
                diagnostics.report(DiagnosticLevel::Error, "ChromaticAberrationFilter", "requires a color input");
                return std::nullopt;
            }
            if (aberration.isIdentity()) {
                diagnostics.reset();
                return FilterOutput{input->surface, input->encoding};
            }
            const auto region = inputRegion(*input, context);
            if (!region) {
                return std::nullopt;
            }
            const float scaleX = static_cast<float>(context.renderScale * context.mapping.scaleX);
            const float scaleY = static_cast<float>(context.renderScale * context.mapping.scaleY);
            const Point offsets[3] = {aberration.redOffset(), aberration.greenOffset(), aberration.blueOffset()};
            ChromaticAberrationDraw values;
            for (size_t channel = 0; channel < 3; ++channel) {
                values.offsets[channel] = {
                    scaleX * static_cast<float>(offsets[channel].x),
                    scaleY * static_cast<float>(offsets[channel].y),
                };
                if (!std::isfinite(values.offsets[channel][0]) || !std::isfinite(values.offsets[channel][1])) {
                    diagnostics.report(DiagnosticLevel::Error, "ChromaticAberrationFilter", "offset exceeds the GPU numeric range");
                    return std::nullopt;
                }
            }
            values.extendsEdges = aberration.extendsEdges();
            // The input surface's pixel bounds: its domain rounded out to pixels; a chain's raster
            // grown for the output holds transparent texels beyond it, which extended edges must not repeat.
            values.bounds = {region->frameMinPx[0], region->frameMinPx[1], region->frameMaxPx[0], region->frameMaxPx[1]};
            values.domain = {-INFINITY, -INFINITY, INFINITY, INFINITY};
            if (const auto &domain = inputs.domain) {
                const double scale = context.renderScale;
                const Rect rect = standardized(*domain);
                // The node's domain in the chain's points: the
                // layer-space growth through the mapping's scale, which keeps the axes' directions.
                const auto range = aberration.offsetRange();
                const double sx = context.mapping.scaleX;
                const double sy = context.mapping.scaleY;
                values.domain = {
                    (float)((rectMinX(rect) + range[0] * sx) * scale),
                    (float)((rectMinY(rect) + range[1] * sy) * scale),
                    (float)((rectMaxX(rect) + range[2] * sx) * scale),
                    (float)((rectMaxY(rect) + range[3] * sy) * scale),
                };
                const auto edge = [](double value, bool low) {
                    // Rounded out, with a tolerance for the scale's rounding.
                    return low ? std::floor(value + 1e-6) : std::ceil(value - 1e-6);
                };
                values.bounds = {
                    std::max(values.bounds[0], (float)edge(rectMinX(rect) * scale, true)),
                    std::max(values.bounds[1], (float)edge(rectMinY(rect) * scale, true)),
                    std::min(values.bounds[2], (float)edge(rectMaxX(rect) * scale, false)),
                    std::min(values.bounds[3], (float)edge(rectMaxY(rect) * scale, false)),
                };
                if (!(values.bounds[2] > values.bounds[0]) || !(values.bounds[3] > values.bounds[1])) {
                    // An empty domain: nothing is drawn.
                    values.bounds = {0, 0, 0, 0};
                }
            }
            draw.emplace();
            draw->values = values;
            draw->inputRegion = *region;
            break;
        }
        case PointwiseFilterKind::luminanceColorMap: {
            const auto &colorMapFilter = static_cast<const LuminanceColorMapFilter &>(filter);
            if (!isColorInput(input)) {
                diagnostics.report(DiagnosticLevel::Error, "LuminanceColorMapFilter", "requires a color input");
                return std::nullopt;
            }
            const auto region = inputRegion(*input, context);
            if (!region) {
                return std::nullopt;
            }
            const float amount = static_cast<float>(colorMapFilter.amount());
            const float overlayOpacity = static_cast<float>(colorMapFilter.overlayOpacity());
            if (!std::isfinite(amount) || !std::isfinite(overlayOpacity)) {
                diagnostics.report(DiagnosticLevel::Error, "LuminanceColorMapFilter", "parameter exceeds the GPU numeric range");
                return std::nullopt;
            }
            LuminanceColorMapDraw values;
            values.amount = amount;
            values.overlayOpacity = overlayOpacity;
            if (const auto &addColor = colorMapFilter.addColor()) {
                values.addColor = premultiplied(*addColor);
            } else {
                const float clamped = std::clamp(static_cast<float>(colorMapFilter.addWhite()), 0.0f, 1.0f);
                values.addColor = {clamped, clamped, clamped, 1.0f};
            }
            draw.emplace();
            draw->inputRegion = *region;
            draw->mipmappedSampling = input->mipmapped;
            if (const auto &colorMap = colorMapFilter.colorMap()) {
                const SurfaceRef mapSurface = backend.colorMapSurface(colorMap);
                if (!mapSurface) {
                    diagnostics.report(DiagnosticLevel::Error, "LuminanceColorMapFilter", "colorMap surface could not be prepared");
                    return std::nullopt;
                }
                const auto &description = mapSurface->description();
                const size_t width = description.allocatedWidth > 0 ? description.allocatedWidth : description.requestedWidth;
                const size_t height = description.allocatedHeight > 0 ? description.allocatedHeight : description.requestedHeight;
                auto mapContent = std::make_shared<RenderContent>();
                mapContent->surface = mapSurface;
                mapContent->encoding = colorEncoding();
                mapContent->state = RenderState::Ready;
                mapContent->frame = {0, 0, static_cast<double>(width), static_cast<double>(height)};
                mapContent->atlasRect = {0, 0, 1, 1};
                mapContent->sampleRect = {0, 0, 1, 1};
                draw->secondary = mapContent;
                draw->secondaryRegion = renderContentRegion(*mapContent, 1.0);
                values.hasColorMap = true;
            }
            draw->values = values;
            break;
        }
    }
    draw->input = input;
    SurfaceRef output = backend.drawPointwiseFilter(*draw);
    if (!output) {
        return std::nullopt;
    }
    diagnostics.reset();
    return FilterOutput{output, colorEncoding(), draw->hasClearPadding(output->description())};
}

std::optional<PointwiseFilterDraw> vibrantColorMatrixCompositeDraw(
    const VibrantColorMatrixFilter &filter,
    const FilterInputs &inputs,
    const RenderContext &context,
    DiagnosticGate &diagnostics
) {
    if (!inputs.result || (!inputs.coverage && filter.preservesSDRInput())) {
        return std::nullopt;
    }
    // The coverage, when there is one, is a surface other than the destination being drawn.
    if (const auto &coverage = inputs.coverage;
        coverage && (!coverage->surface ||
                     coverage->surface->backendObject() ==
                         (inputs.result->surface ? inputs.result->surface->backendObject() : nullptr))) {
        return std::nullopt;
    }
    if (!isColorInput(inputs.result)) {
        diagnostics.report(DiagnosticLevel::Error, "VibrantColorMatrixFilter", "requires a color input");
        return std::nullopt;
    }
    return vibrantDraw(filter, inputs, context, diagnostics);
}

std::optional<PointwiseFilterDraw> luminanceCurveMapDraw(
    const LuminanceCurveMapFilter &filter,
    const std::shared_ptr<RenderContent> &input,
    const RenderContext &context,
    const FilterChainNode *followingMatrix
) {
    if (!isColorInput(input)) {
        return std::nullopt;
    }
    const float amount = static_cast<float>(filter.amount());
    if (amount == 0.0f) {
        return std::nullopt;
    }
    const auto region = inputRegion(*input, context);
    if (!region) {
        return std::nullopt;
    }
    PointwiseFilterDraw draw;
    LuminanceCurveMapDraw values{
        curveHornerCoefficients(filter.values()),
        amount,
        followingMatrix && followingMatrix->colorMatrix
            ? std::optional{emitColorMatrix(
                  *followingMatrix->colorMatrix, followingMatrix->colorMatrixMode, {1, 1, 1, 1}, false
              )}
            : std::nullopt,
    };
    draw.values = values;
    draw.input = input;
    draw.inputRegion = *region;
    draw.mipmappedSampling = input->mipmapped;
    return draw;
}

} // namespace ipr::rendering
