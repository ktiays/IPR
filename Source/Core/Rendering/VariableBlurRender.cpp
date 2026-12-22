//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/VariableBlurRender.h"
#include "Rendering/FrameBuilder.h"
#include "Scene/VariableBlurFilter.h"
#include <algorithm>
#include <cmath>

namespace ipr::rendering {

double variableBlurLodForSigma(double sigma) {
    if (!(sigma > 0.0)) {
        return 0.0;
    }
    return 0.5 * std::log2(1.0 + (12.0 / 11.0) * sigma * sigma);
}

int variableBlurLevels(double radius, double side) {
    const int bySide = static_cast<int>(std::floor(std::log2(std::max(1.0, side)))) + 1;
    if (!(radius > 0.0)) {
        return 1;
    }
    const double maxLod = variableBlurLodForSigma(kVariableBlurSigmaScale * radius);
    const int byRadius = std::max(2, static_cast<int>(std::ceil(maxLod)) + 1);
    return std::min(bySide, byRadius);
}

std::optional<VariableBlurChain> variableBlurChain(const VariableBlurChainRequest &request) {
    if (!(request.largest > 0.0) || !(request.frameMaxX > request.frameMinX) || !(request.frameMaxY > request.frameMinY)) {
        return std::nullopt;
    }
    VariableBlurChain chain;
    chain.levels = variableBlurLevels(request.largest, request.side);
    if (request.smallest && chain.levels > 1) {
        const double minLod = variableBlurLodForSigma(kVariableBlurSigmaScale * *request.smallest);
        chain.skipsBaseLevel = static_cast<int>(std::floor(minLod)) >= 1;
    }
    const int alignExp = request.alignmentShift + std::min(chain.levels, request.alignmentCap);
    const double alignment = std::ldexp(1.0, alignExp);
    const double outset = kVariableBlurOutset * request.largest;
    const double minX = std::floor((request.anchorX + request.frameMinX - outset) / alignment) * alignment - request.anchorX;
    const double minY = std::floor((request.anchorY + request.frameMinY - outset) / alignment) * alignment - request.anchorY;
    const double maxX = std::ceil((request.anchorX + request.frameMaxX + outset) / alignment) * alignment - request.anchorX;
    const double maxY = std::ceil((request.anchorY + request.frameMaxY + outset) / alignment) * alignment - request.anchorY;
    chain.originX = minX;
    chain.originY = minY;
    chain.fullWidth = static_cast<uint32_t>(maxX - minX);
    chain.fullHeight = static_cast<uint32_t>(maxY - minY);
    if (chain.width() == 0 || chain.height() == 0 || chain.count() < 1) {
        return std::nullopt;
    }
    return chain;
}

std::optional<FilterOutput> drawVariableBlur(
    const VariableBlurFilter &filter,
    const FilterInputs &inputs,
    FilterChainBackend &backend,
    DiagnosticGate &diagnostics
) {
    const auto input = inputs.result;
    if (!input || !input->surface || input->encoding.kind != RenderContentKind::Color) {
        diagnostics.report(DiagnosticLevel::Error, "VariableBlurFilter", "requires a color input");
        return std::nullopt;
    }
    VariableBlurDraw draw;
    draw.input = input;
    if (const auto mask = filter.mask()) {
        draw.hasMask = true;
        draw.mask = inputs.sourceForLayer(mask);
        if (draw.mask && (!draw.mask->surface || draw.mask->encoding.kind != RenderContentKind::Color)) {
            diagnostics.report(DiagnosticLevel::Error, "VariableBlurFilter", "requires a color mask");
            return std::nullopt;
        }
    }
    draw.drawsFill = filter.drawsFill();
    if (const auto fillMask = filter.fillMask(); draw.drawsFill && fillMask) {
        draw.hasFillMask = true;
        draw.fillMask = fillMask == filter.mask() ? draw.mask : inputs.sourceForLayer(fillMask);
        if (draw.fillMask && (!draw.fillMask->surface || draw.fillMask->encoding.kind != RenderContentKind::Color)) {
            diagnostics.report(DiagnosticLevel::Error, "VariableBlurFilter", "requires a color fill mask");
            return std::nullopt;
        }
    }
    const RenderContext &context = backend.context();
    const double renderScale = context.renderScale;
    const double radius = std::max(0.0, filter.radius() * renderScale);
    const double fillRadius = draw.drawsFill ? std::max(0.0, filter.fillRadius() * renderScale) : 0.0;
    const double largest = std::max(radius, fillRadius);
    if (largest <= 0.0) {
        return FilterOutput{input->surface, input->encoding};
    }
    draw.format = intermediatePixelFormat(backend.destinationPrecision());
    if (!draw.hasMask) {
        draw.transparent = true;
    } else {
        const Size drawable = context.drawablePixelSize;
        if (static_cast<uint32_t>(drawable.width) == 0 || static_cast<uint32_t>(drawable.height) == 0) {
            return std::nullopt;
        }
        const double framePixelWidth = std::fabs(input->frame.size.width) * renderScale;
        const double framePixelHeight = std::fabs(input->frame.size.height) * renderScale;
        if (!(framePixelWidth > 0.0) || !(framePixelHeight > 0.0)) {
            return std::nullopt;
        }
        const auto anchor = context.targetPixelGridAnchor();
        VariableBlurChainRequest request;
        request.frameMinX = static_cast<float>(minX(input->frame) * renderScale);
        request.frameMinY = static_cast<float>(minY(input->frame) * renderScale);
        request.frameMaxX = static_cast<float>(maxX(input->frame) * renderScale);
        request.frameMaxY = static_cast<float>(maxY(input->frame) * renderScale);
        request.side = std::max(framePixelWidth, framePixelHeight);
        request.anchorX = anchor[0];
        request.anchorY = anchor[1];
        request.alignmentShift = static_cast<int>(std::ceil(std::log2(context.filterBufferScale)));
        request.largest = largest;
        const auto chain = variableBlurChain(request);
        if (!chain) {
            return std::nullopt;
        }
        draw.chain = *chain;
        draw.maxBlur = static_cast<float>(kVariableBlurSigmaScale * radius);
        draw.fillRadius = static_cast<float>(kVariableBlurSigmaScale * fillRadius);
        double darken = filter.fillDarkenOpacity();
        double lighten = filter.fillLightenOpacity();
        if (darken + lighten > 1.0) {
            const double sum = darken + lighten;
            darken /= sum;
            lighten /= sum;
        }
        draw.darkenOpacity = static_cast<float>(darken);
        draw.lightenOpacity = static_cast<float>(lighten);
        draw.normalOpacity = static_cast<float>(filter.fillNormalOpacity());
        draw.normalizesEdges = filter.normalizesEdges();
        draw.fade = filter.fade();
    }
    SurfaceRef output = backend.drawVariableBlur(draw);
    if (!output) {
        return std::nullopt;
    }
    diagnostics.reset();
    return FilterOutput{output, colorEncoding()};
}

} // namespace ipr::rendering
