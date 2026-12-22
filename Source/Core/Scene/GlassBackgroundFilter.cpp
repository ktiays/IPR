//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/GlassBackgroundFilter.h"
#include "Rendering/GlassBackgroundRender.h"
#include "Rendering/VariableBlurRender.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace ipr {
namespace {
bool finite(double value) {
    return std::isfinite(value);
}

double finiteOr(double value, double previous) {
    return std::isfinite(value) ? value : previous;
}

double opacity(double value, double previous) {
    return std::clamp(finiteOr(value, previous), 0.0, 1.0);
}

bool finite(Color value) {
    return std::isfinite(value.red) && std::isfinite(value.green) && std::isfinite(value.blue) && std::isfinite(value.alpha);
}

/// Converts a straight colour to premultiplied form for glass colour-matrix fill parameters.
Color premultiplied(Color color) {
    return {color.red * color.alpha, color.green * color.alpha, color.blue * color.alpha, color.alpha};
}

Color straight(Color color) {
    if (!(color.alpha > 0)) {
        return {0, 0, 0, 0};
    }
    return {color.red / color.alpha, color.green / color.alpha, color.blue / color.alpha, color.alpha};
}
} // namespace

GlassBackgroundFilter::GlassBackgroundFilter() {
    // IPR's glass starts with every effect off but the inner refraction.
    auto &in = inputs_;
    in.innerRefractionAmount = -12;
    in.innerRefractionHeight = 20;
    in.outerRefractionAmount = 0;
    in.outerRefractionHeight = 0;
    in.refractionDistance0 = -1;
    in.refractionDistance1 = 0;
    in.refractionOpacity = 0;
    in.blurRadius = 0;
    in.blurOpacity0 = in.blurOpacity1 = in.blurOpacity2 = in.blurOpacity3 = 0;
    in.blurDistance0 = -40;
    in.blurDistance1 = -20;
    in.blurDistance2 = -8;
    in.blurDistance3 = -2;
    in.bleedAmount = 0;
    in.bleedHeight = 0;
    in.bleedBlurRadius = 0;
    in.bleedOpacity = 0;
    in.bleedDistance0 = 1;
    in.bleedDistance1 = 0;
    in.bleedColorMatrixWhite = 1;
    in.bleedColorMatrixBlack = 0.9;
    in.bleedColorMatrixSaturation = 1.2;
    in.bleedDarkenBlend = true;
    in.shadowOpacity = 0;
    in.shadowOffset = {0, 0};
    in.shadowVibrancyContribution = 0;
}

bool GlassBackgroundFilter::setShape(std::shared_ptr<SDFLayer> shape) {
    return assign(shape_, std::move(shape));
}

bool GlassBackgroundFilter::setInputs(const GlassBackgroundInputs &value) {
    return assign(inputs_, value);
}

GlassInnerRefraction GlassBackgroundFilter::innerRefraction() const {
    return {inputs_.innerRefractionAmount, inputs_.innerRefractionHeight};
}

bool GlassBackgroundFilter::setInnerRefraction(GlassInnerRefraction value) {
    if (!finite(value.amount) || !finite(value.height)) {
        return false;
    }
    auto next = inputs_;
    next.innerRefractionAmount = value.amount;
    next.innerRefractionHeight = value.height;
    return setInputs(next);
}

GlassOuterRefraction GlassBackgroundFilter::outerRefraction() const {
    return {inputs_.outerRefractionAmount, inputs_.outerRefractionHeight,
        {(float)inputs_.refractionDistance0, (float)inputs_.refractionDistance1}, inputs_.refractionOpacity};
}

bool GlassBackgroundFilter::setOuterRefraction(GlassOuterRefraction value) {
    const auto previous = outerRefraction();
    auto next = inputs_;
    next.outerRefractionAmount = finiteOr(value.amount, previous.amount);
    next.outerRefractionHeight = finiteOr(value.height, previous.height);
    if (finite(value.distances.start) && finite(value.distances.end)) {
        next.refractionDistance0 = value.distances.start;
        next.refractionDistance1 = value.distances.end;
    }
    next.refractionOpacity = opacity(value.opacity, previous.opacity);
    return setInputs(next);
}

GlassBlur GlassBackgroundFilter::blur() const {
    return {inputs_.blurRadius,
        {(float)inputs_.blurDistance0, (float)inputs_.blurDistance1, (float)inputs_.blurDistance2, (float)inputs_.blurDistance3},
        {(float)inputs_.blurOpacity0, (float)inputs_.blurOpacity1, (float)inputs_.blurOpacity2, (float)inputs_.blurOpacity3}};
}

bool GlassBackgroundFilter::setBlur(GlassBlur value) {
    auto next = inputs_;
    next.blurRadius = finite(value.radius) ? std::max(0.0, value.radius) : 0;
    if (finite(value.distances.first) && finite(value.distances.second) && finite(value.distances.third) &&
        finite(value.distances.fourth)) {
        next.blurDistance0 = value.distances.first;
        next.blurDistance1 = value.distances.second;
        next.blurDistance2 = value.distances.third;
        next.blurDistance3 = value.distances.fourth;
    }
    next.blurOpacity0 = opacity(value.widths.first, 0);
    next.blurOpacity1 = opacity(value.widths.second, 0);
    next.blurOpacity2 = opacity(value.widths.third, 0);
    next.blurOpacity3 = opacity(value.widths.fourth, 0);
    return setInputs(next);
}

bool GlassBackgroundFilter::hasBlur() const {
    return inputs_.blurRadius > 0 && (inputs_.blurOpacity0 > 0 || inputs_.blurOpacity1 > 0 || inputs_.blurOpacity2 > 0 ||
                                        inputs_.blurOpacity3 > 0);
}

GlassBlurFill GlassBackgroundFilter::blurFill() const {
    return {inputs_.blurFillBlurRadius, inputs_.blurFillDarkenOpacity, inputs_.blurFillLightenOpacity,
        inputs_.blurFillNormalOpacity};
}

bool GlassBackgroundFilter::setBlurFill(GlassBlurFill value) {
    const auto previous = blurFill();
    auto next = inputs_;
    next.blurFillBlurRadius = std::max(0.0, finiteOr(value.radius, previous.radius));
    next.blurFillDarkenOpacity = opacity(value.darkenOpacity, previous.darkenOpacity);
    next.blurFillLightenOpacity = opacity(value.lightenOpacity, previous.lightenOpacity);
    next.blurFillNormalOpacity = opacity(value.normalOpacity, previous.normalOpacity);
    return setInputs(next);
}

bool GlassBackgroundFilter::hasBlurFill() const {
    return inputs_.blurFillDarkenOpacity > 0 || inputs_.blurFillLightenOpacity > 0 || inputs_.blurFillNormalOpacity > 0;
}

GlassRingShadow GlassBackgroundFilter::ringShadow() const {
    return {inputs_.ringShadowStrokeWidth, inputs_.ringShadowBlurRadius, inputs_.ringShadowOffset,
        inputs_.ringShadowOpacity, inputs_.ringShadowMask};
}

bool GlassBackgroundFilter::setRingShadow(GlassRingShadow value) {
    const auto previous = ringShadow();
    auto next = inputs_;
    next.ringShadowStrokeWidth = std::max(0.0, finiteOr(value.width, previous.width));
    next.ringShadowBlurRadius = std::max(0.0, finiteOr(value.blurRadius, previous.blurRadius));
    next.ringShadowOffset = finiteOr(value.offset, previous.offset);
    next.ringShadowOpacity = opacity(value.opacity, previous.opacity);
    next.ringShadowMask = opacity(value.mask, previous.mask);
    return setInputs(next);
}

bool GlassBackgroundFilter::hasRingShadow() const {
    return inputs_.ringShadowOpacity > 0 && inputs_.ringShadowStrokeWidth > 0;
}

GlassDropShadow GlassBackgroundFilter::dropShadow() const {
    return {inputs_.shadowOpacity, inputs_.shadowRadius, inputs_.shadowOffset.x, inputs_.shadowOffset.y,
        inputs_.shadowColorMatrixFillColor};
}

bool GlassBackgroundFilter::setDropShadow(GlassDropShadow value) {
    const auto previous = dropShadow();
    value.opacity = opacity(value.opacity, previous.opacity);
    value.radius = std::max(0.0, finiteOr(value.radius, previous.radius));
    value.offsetX = finiteOr(value.offsetX, previous.offsetX);
    value.offsetY = finiteOr(value.offsetY, previous.offsetY);
    if (!finite(value.color)) {
        value.color = previous.color;
    }
    auto next = inputs_;
    // A shadow with no radius is disabled; keep the default radius so its reciprocal stays finite.
    next.shadowOpacity = value.radius > 0 ? value.opacity : 0;
    next.shadowRadius = value.radius > 0 ? value.radius : GlassBackgroundInputs{}.shadowRadius;
    next.shadowOffset = {value.offsetX, value.offsetY};
    next.shadowColorMatrixFillColor = value.color;
    next.shadowVibrancyContribution = 0;
    return setInputs(next);
}

bool GlassBackgroundFilter::hasDropShadow() const {
    const auto color = inputs_.shadowColorMatrixFillColor;
    return inputs_.shadowOpacity > 0 && inputs_.shadowRadius > 0 &&
           (color.red != 0 || color.green != 0 || color.blue != 0 || color.alpha != 0);
}

GlassHighlightResponse GlassBackgroundFilter::keyFillHighlight() const {
    if (!(inputs_.keyFillHighlightAmount > 0)) {
        return dormantHighlight_;
    }
    GlassHighlightResponse value;
    value.amount = inputs_.keyFillHighlightAmount;
    value.height = inputs_.keyFillHighlightHeight;
    value.angle = inputs_.keyFillHighlightAngle;
    value.spread = inputs_.keyFillHighlightSpread;
    value.offset = inputs_.keyFillHighlightEffectOffset;
    value.colorBias = inputs_.keyFillHighlightColorBias;
    return value;
}

bool GlassBackgroundFilter::setKeyFillHighlight(GlassHighlightResponse value) {
    if (!finite(value.amount) || !finite(value.height) || !finite(value.angle) || !finite(value.spread) ||
        !finite(value.offset) || !finite(value.colorBias)) {
        return false;
    }
    value.amount = std::clamp(value.amount, 0.0, 1.0);
    value.height = std::max(0.0, value.height);
    value.spread = std::clamp(value.spread, 0.0, std::numbers::pi);
    value.colorBias = std::clamp(value.colorBias, -1.0, 1.0);
    const bool dormantChanged = value.amount > 0 ? false : !(value == dormantHighlight_);
    if (!(value.amount > 0)) {
        dormantHighlight_ = value;
    }
    auto next = inputs_;
    next.keyFillHighlightAmount = value.amount;
    // A highlight with zero amount draws nothing; clear height and offset so no highlight variant is needed.
    next.keyFillHighlightHeight = value.amount > 0 ? value.height : 0;
    next.keyFillHighlightAngle = value.angle;
    next.keyFillHighlightSpread = value.spread;
    next.keyFillHighlightSpreadSDR.reset();
    next.keyFillHighlightEffectOffset = value.amount > 0 ? value.offset : 0;
    next.keyFillHighlightColorBias = value.colorBias;
    return setInputs(next) || dormantChanged;
}

GlassFace GlassBackgroundFilter::face() const {
    GlassFace value;
    value.colorTransfer = {(float)inputs_.faceColorMatrixWhite, (float)inputs_.faceColorMatrixBlack,
        (float)inputs_.faceColorMatrixSaturation};
    value.fillColor = straight(inputs_.faceColorMatrixFillColor);
    value.opacity = inputs_.faceOpacity;
    value.maxLuminanceComplement = 1 - inputs_.faceColorMatrixMaxLumaSDR.value_or(inputs_.faceColorMatrixMaxLuma);
    return value;
}

bool GlassBackgroundFilter::setFace(GlassFace value) {
    const auto previous = face();
    auto next = inputs_;
    next.faceColorMatrixWhite = finiteOr(value.colorTransfer.white, previous.colorTransfer.white);
    next.faceColorMatrixBlack = finiteOr(value.colorTransfer.black, previous.colorTransfer.black);
    next.faceColorMatrixSaturation = std::max(0.0, finiteOr(value.colorTransfer.saturation, previous.colorTransfer.saturation));
    Color fill = finite(value.fillColor) ? value.fillColor : previous.fillColor;
    fill = {std::clamp(fill.red, 0.0f, 1.0f), std::clamp(fill.green, 0.0f, 1.0f), std::clamp(fill.blue, 0.0f, 1.0f),
        std::clamp(fill.alpha, 0.0f, 1.0f)};
    next.faceColorMatrixFillColor = premultiplied(fill);
    next.faceOpacity = opacity(value.opacity, previous.opacity);
    next.faceColorMatrixMaxLuma = 1 - opacity(value.maxLuminanceComplement, previous.maxLuminanceComplement);
    next.faceColorMatrixMaxLumaSDR.reset();
    return setInputs(next);
}

GlassBleed GlassBackgroundFilter::bleed() const {
    return {inputs_.bleedAmount, inputs_.bleedHeight, inputs_.bleedBlurRadius, inputs_.renderedBleedOpacity(),
        {(float)inputs_.bleedDistance0, (float)inputs_.bleedDistance1},
        {(float)inputs_.bleedColorMatrixWhite, (float)inputs_.bleedColorMatrixBlack,
            (float)inputs_.bleedColorMatrixSaturation},
        inputs_.bleedDarkenBlend};
}

bool GlassBackgroundFilter::setBleed(GlassBleed value) {
    const auto previous = bleed();
    auto next = inputs_;
    next.bleedAmount = finiteOr(value.amount, previous.amount);
    next.bleedHeight = finiteOr(value.height, previous.height);
    next.bleedBlurRadius = std::max(0.0, finiteOr(value.blurRadius, previous.blurRadius));
    next.bleedOpacity = opacity(value.opacity, previous.opacity);
    if (finite(value.distances.start) && finite(value.distances.end)) {
        next.bleedDistance0 = value.distances.start;
        next.bleedDistance1 = value.distances.end;
    }
    if (finite(value.colorTransfer.white) && finite(value.colorTransfer.black) && finite(value.colorTransfer.saturation)) {
        next.bleedColorMatrixWhite = value.colorTransfer.white;
        next.bleedColorMatrixBlack = value.colorTransfer.black;
        next.bleedColorMatrixSaturation = value.colorTransfer.saturation;
    }
    next.bleedDarkenBlend = value.darkenBlend;
    return setInputs(next);
}

Rect GlassBackgroundFilter::outputBounds(Rect bounds) const {
    const rendering::GlassRect layer{bounds.origin.x, bounds.origin.y, bounds.size.width, bounds.size.height};
    rendering::GlassRect quad = rendering::glassBackgroundTextureQuad(inputs_, layer);
    const auto unite = [&](rendering::GlassRect rect) {
        if (!(rect.width > 0) || !(rect.height > 0)) {
            return;
        }
        const double x = std::min(quad.x, rect.x);
        const double y = std::min(quad.y, rect.y);
        quad = {x, y, std::max(quad.x + quad.width, rect.x + rect.width) - x,
            std::max(quad.y + quad.height, rect.y + rect.height) - y};
    };
    // Where the shadow's opacity is zero the outer parts draw nothing (the fragment discards them).
    if (inputs_.shadowOpacity > 0) {
        const double shadow = 2 * inputs_.shadowRadius;
        unite({layer.x + inputs_.shadowOffset.x - shadow, layer.y + inputs_.shadowOffset.y - shadow,
            layer.width + 2 * shadow, layer.height + 2 * shadow});
    }
    return {quad.x, quad.y, quad.width, quad.height};
}

double GlassBackgroundFilter::regionOfInterestOutset() const {
    const auto &in = inputs_;
    constexpr double tail = 2.0 * rendering::kVariableBlurOutset;
    double reach = 0;
    if (in.shadowOpacity > 0) {
        const double moved = std::max(std::abs(in.shadowOffset.x), std::abs(in.shadowOffset.y));
        reach = std::max(reach, in.shadowRadius * rendering::gaussianExpansionFactor(in.shadowOpacity) + moved);
    }
    if (in.ringShadowOpacity > 0) {
        const double opacity = (1.0 - std::min(in.ringShadowMask, 0.0)) * in.ringShadowOpacity;
        reach = std::max(
            reach,
            in.ringShadowBlurRadius * std::numbers::sqrt2 * rendering::gaussianExpansionFactor(opacity) +
                std::abs(in.ringShadowOffset)
        );
    }
    if (in.shadowOpacity > 0 && in.shadowVibrancyContribution > 0) {
        reach = std::max(
            reach, in.shadowBlurRadiusRead() * tail + std::abs(in.shadowDistanceOffset) + std::abs(in.shadowAmount)
        );
    }
    reach = std::max(reach, -in.keyFillHighlightEffectOffset);
    reach = std::max(
        reach, in.blurRadius * tail + std::abs(in.aberrationAmount) + std::abs(in.innerRefractionAmount)
    );
    reach = std::max(reach, in.blurFillBlurRadiusRead() * tail);
    if (in.refractionOpacity > 0) {
        reach = std::max(
            reach, in.blurRadius * tail + std::abs(in.aberrationAmount) + std::abs(in.outerRefractionAmount)
        );
    }
    if (in.bleedOpacity.value_or(0) > 0) {
        reach = std::max(reach, in.bleedBlurRadius * tail + std::abs(in.bleedAmount));
    }
    return reach + 1;
}

Rect GlassBackgroundFilter::domainOfDefinition(Rect domain, Rect bounds, Rect backdropBounds) const {
    const auto &in = inputs_;
    const auto empty = [](const Rect &rect) { return !(rect.size.width > 0) || !(rect.size.height > 0); };
    const auto grow = [&](Rect rect, double amount) {
        if (empty(rect) || !std::isfinite(std::max(rect.size.width, rect.size.height))) {
            return rect;
        }
        rect.origin.x -= amount;
        rect.origin.y -= amount;
        rect.size.width += 2 * amount;
        rect.size.height += 2 * amount;
        return empty(rect) ? Rect{} : rect;
    };
    const auto intersect = [&](const Rect &a, const Rect &b) {
        if (empty(a) || empty(b)) {
            return Rect{};
        }
        const double x = std::max(a.origin.x, b.origin.x);
        const double y = std::max(a.origin.y, b.origin.y);
        const double maxX = std::min(a.origin.x + a.size.width, b.origin.x + b.size.width);
        const double maxY = std::min(a.origin.y + a.size.height, b.origin.y + b.size.height);
        return maxX > x && maxY > y ? Rect{x, y, maxX - x, maxY - y} : Rect{};
    };
    const auto unite = [&](const Rect &a, const Rect &b) {
        if (empty(a)) {
            return b;
        }
        if (empty(b)) {
            return a;
        }
        const double x = std::min(a.origin.x, b.origin.x);
        const double y = std::min(a.origin.y, b.origin.y);
        return Rect{x, y, std::max(a.origin.x + a.size.width, b.origin.x + b.size.width) - x,
            std::max(a.origin.y + a.size.height, b.origin.y + b.size.height) - y};
    };
    // Blur reach within the layer bounds.
    const double blur = std::max({in.bleedBlurRadiusRead(), in.blurRadius, in.blurFillBlurRadiusRead()});
    Rect result = intersect(grow(domain, blur * (2.0 * rendering::kVariableBlurOutset)), bounds);
    // Drop shadow outset by radius and blur, shifted by shadow offset.
    Rect shadow = grow(domain, rendering::gaussianExpansionFactor(in.shadowOpacity) * (in.shadowBlurRadiusRead() + in.shadowRadius));
    shadow.origin.x += in.shadowOffset.x;
    shadow.origin.y += in.shadowOffset.y;
    if (in.shadowVibrancyContribution > 0) {
        shadow = intersect(shadow, backdropBounds);
    }
    result = unite(result, shadow);
    result = unite(result, intersect(grow(domain, -in.keyFillHighlightEffectOffset), backdropBounds));
    // Ring shadow outset by its blur and shifted by its vertical offset.
    const double opacity = (1.0 - std::min(in.ringShadowMask, 0.0)) * in.ringShadowOpacity;
    Rect ring = grow(domain, in.ringShadowBlurRadius * std::numbers::sqrt2 * rendering::gaussianExpansionFactor(opacity));
    ring.origin.y += in.ringShadowOffset;
    if (in.ringShadowMask >= 1) {
        ring = intersect(ring, bounds);
    }
    return unite(result, ring);
}

bool GlassBackgroundFilter::setVisualization(GlassVisualization visualization) {
    return assign(visualization_, visualization);
}

} // namespace ipr
