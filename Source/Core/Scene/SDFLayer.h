//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Layer.h"
#include "Scene/SDFEffect.h"
#include <algorithm>
#include <cmath>

namespace ipr {

class SDFLayer : public Layer {
public:
    SDFLayer() = default;
    bool hasIntrinsicContent() const override { return true; }
    std::shared_ptr<Layer> makeRenderCopy() const override {
        return std::shared_ptr<Layer>(new SDFLayer(RenderCopy{renderID()}));
    }
    void copyRenderState(const Layer &source) override {
        Layer::copyRenderState(source);
        const auto &field = static_cast<const SDFLayer &>(source);
        setSmoothness(field.smoothness_);
        setGaussianRadius(field.gaussianRadius_);
        setEffectOffset(field.effectOffset_);
        setEffect(field.effect_);
    }

    /// The width of the union of overlapping elements, in the layer's points; zero is the minimum.
    double smoothness() const { return smoothness_; }
    bool setSmoothness(double value) {
        value = std::isfinite(value) ? value : 0.0;
        if (smoothness_ == value) {
            return false;
        }
        smoothness_ = value;
        setNeedsRedraw();
        return true;
    }

    /// The standard deviation, in points, of the Gaussian applied to the merged field; the blur
    /// resolves the field by dividing distances by blurred coverage and normalizing gradients.
    /// Zero leaves the field unblurred.
    double gaussianRadius() const { return gaussianRadius_; }
    bool setGaussianRadius(double value) {
        value = std::isfinite(value) ? std::max(0.0, value) : 0.0;
        if (gaussianRadius_ == value) {
            return false;
        }
        gaussianRadius_ = value;
        setNeedsRedraw();
        return true;
    }

    /// Moves the contour the effect reads: added to every distance before the effect, in points.
    double effectOffset() const { return effectOffset_; }
    bool setEffectOffset(double value) {
        value = std::isfinite(value) ? value : 0.0;
        if (effectOffset_ == value) {
            return false;
        }
        effectOffset_ = value;
        setNeedsRedraw();
        return true;
    }

    const SDFEffect &effect() const { return effect_; }
    bool setEffect(SDFEffect value) {
        if (effect_ == value) {
            return false;
        }
        effect_ = std::move(value);
        setNeedsRedraw();
        return true;
    }

protected:
    explicit SDFLayer(RenderCopy copy) : Layer(copy) {}

private:
    double smoothness_ = 0;
    double gaussianRadius_ = 0;
    double effectOffset_ = 0;
    SDFEffect effect_ = SDFVisualizationEffect{};
};

} // namespace ipr
