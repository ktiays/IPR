//
//  Created by ktiays on 2026/9/19.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/GlassForegroundRender.h"
#include "Scene/Filter.h"
#include "Scene/GlassForegroundInputs.h"
#include "Scene/SDFLayer.h"
#include <cmath>

namespace ipr {

/// Foreground glass refraction and spectral dispersion filter: resamples its input along the shape's
/// gradient, masked by silhouette coverage and an edge opacity ramp. Non-finite inputs are ignored.
class GlassForegroundFilter : public Filter {
    public:
    std::shared_ptr<Filter> makeCopy() const override {
        return std::make_shared<GlassForegroundFilter>(*this);
    }

    void copyParameters(const Filter &source) override {
        *this = static_cast<const GlassForegroundFilter &>(source);
    }

    std::vector<std::shared_ptr<Layer>> referencedLayers() const override {
        return {shape_};
    }

    void setReferencedLayers(const std::vector<std::shared_ptr<Layer>> &layers) override {
        shape_ = referencedLayer<SDFLayer>(layers, 0);
    }

    bool allowsRasterCaching() const override {
        return true;
    }

    std::shared_ptr<SDFLayer> shape() const {
        return shape_;
    }

    bool setShape(std::shared_ptr<SDFLayer> value) {
        return assign(shape_, std::move(value));
    }

    std::vector<std::shared_ptr<Layer>> sourceLayers() const override {
        return shape_ ? std::vector<std::shared_ptr<Layer>>{shape_} : std::vector<std::shared_ptr<Layer>>{};
    }

    bool carriesAxisScale() const override {
        return true;
    }

    double regionOfInterestOutset() const override {
        return rendering::glassForegroundOutset(inputs_);
    }

    double inputMargin() const override {
        return regionOfInterestOutset();
    }

    // The draw stays within the layer's raster extent (both source surface and output), so output
    // bounds do not grow (`Filter::outputBounds`).

    const GlassForegroundInputs &inputs() const {
        return inputs_;
    }

    /// Sets every input; returns whether any changed. Non-finite values keep the previous ones.
    bool setInputs(const GlassForegroundInputs &value) {
        GlassForegroundInputs next = inputs_;
        const auto take = [](double &slot, double candidate) {
            if (std::isfinite(candidate)) {
                slot = candidate;
            }
        };
        take(next.refractionAmount, value.refractionAmount);
        take(next.refractionHeight, value.refractionHeight);
        take(next.refractionOffset, value.refractionOffset);
        take(next.refractionAngle, value.refractionAngle);
        take(next.aberrationAmount, value.aberrationAmount);
        take(next.aberrationHeight, value.aberrationHeight);
        take(next.aberrationOffset, value.aberrationOffset);
        take(next.aberrationAngle, value.aberrationAngle);
        take(next.edgeStart, value.edgeStart);
        take(next.edgeEnd, value.edgeEnd);
        take(next.edgeOpacityStart, value.edgeOpacityStart);
        take(next.edgeOpacityEnd, value.edgeOpacityEnd);
        return assign(inputs_, next);
    }

    double aberrationAmount() const {
        return inputs_.aberrationAmount;
    }

    bool setAberrationAmount(double value) {
        return setInput(&GlassForegroundInputs::aberrationAmount, value);
    }

    double aberrationHeight() const {
        return inputs_.aberrationHeight;
    }

    bool setAberrationHeight(double value) {
        return setInput(&GlassForegroundInputs::aberrationHeight, value);
    }

    double aberrationOffset() const {
        return inputs_.aberrationOffset;
    }

    bool setAberrationOffset(double value) {
        return setInput(&GlassForegroundInputs::aberrationOffset, value);
    }

    double aberrationAngle() const {
        return inputs_.aberrationAngle;
    }

    bool setAberrationAngle(double value) {
        return setInput(&GlassForegroundInputs::aberrationAngle, value);
    }

    double refractionAmount() const {
        return inputs_.refractionAmount;
    }

    bool setRefractionAmount(double value) {
        return setInput(&GlassForegroundInputs::refractionAmount, value);
    }

    double refractionHeight() const {
        return inputs_.refractionHeight;
    }

    bool setRefractionHeight(double value) {
        return setInput(&GlassForegroundInputs::refractionHeight, value);
    }

    double refractionOffset() const {
        return inputs_.refractionOffset;
    }

    bool setRefractionOffset(double value) {
        return setInput(&GlassForegroundInputs::refractionOffset, value);
    }

    double refractionAngle() const {
        return inputs_.refractionAngle;
    }

    bool setRefractionAngle(double value) {
        return setInput(&GlassForegroundInputs::refractionAngle, value);
    }

    double edgeStart() const {
        return inputs_.edgeStart;
    }

    bool setEdgeStart(double value) {
        return setInput(&GlassForegroundInputs::edgeStart, value);
    }

    double edgeEnd() const {
        return inputs_.edgeEnd;
    }

    bool setEdgeEnd(double value) {
        return setInput(&GlassForegroundInputs::edgeEnd, value);
    }

    /// Held as set; `render` clamps it to [0, 1].
    double edgeOpacityStart() const {
        return inputs_.edgeOpacityStart;
    }

    bool setEdgeOpacityStart(double value) {
        return setInput(&GlassForegroundInputs::edgeOpacityStart, value);
    }

    double edgeOpacityEnd() const {
        return inputs_.edgeOpacityEnd;
    }

    bool setEdgeOpacityEnd(double value) {
        return setInput(&GlassForegroundInputs::edgeOpacityEnd, value);
    }

    private:
    bool setInput(double GlassForegroundInputs::*member, double value) {
        return std::isfinite(value) && assign(inputs_.*member, value);
    }

    std::shared_ptr<SDFLayer> shape_;
    GlassForegroundInputs inputs_;
};

} // namespace ipr
