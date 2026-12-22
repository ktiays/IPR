//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Layer.h"
#include <cmath>

namespace ipr {

/// How an element combines with the field drawn before it.
enum class SDFElementOperation : uint8_t {
    Union,
    Subtraction,
};

class SDFElementLayer : public Layer {
public:
    SDFElementLayer() = default;
    std::shared_ptr<Layer> makeRenderCopy() const override {
        return std::shared_ptr<Layer>(new SDFElementLayer(RenderCopy{renderID()}));
    }
    void copyRenderState(const Layer &source) override {
        Layer::copyRenderState(source);
        const auto &element = static_cast<const SDFElementLayer &>(source);
        setOperation(element.operation_);
        setGradientOvalization(element.gradientOvalization_);
        setHitTestsAsFill(element.hitTestsAsFill_);
    }

    SDFElementOperation operation() const { return operation_; }
    bool setOperation(SDFElementOperation value) {
        return assign(operation_, value, LayerChange::Content);
    }

    /// How far the field's gradient turns toward the element's elliptical radial direction
    /// (x, y × width / height): 0 keeps the contour's normal, 1 the radial direction.
    double gradientOvalization() const { return gradientOvalization_; }
    bool setGradientOvalization(double value) {
        return assign(gradientOvalization_, std::isfinite(value) ? value : 0.0, LayerChange::Content);
    }

    bool hitTestsAsFill() const { return hitTestsAsFill_; }
    bool setHitTestsAsFill(bool value) {
        return assign(hitTestsAsFill_, value, LayerChange::Content);
    }

protected:
    explicit SDFElementLayer(RenderCopy copy) : Layer(copy) {}

private:
    SDFElementOperation operation_ = SDFElementOperation::Union;
    double gradientOvalization_ = 0;
    bool hitTestsAsFill_ = false;
};

} // namespace ipr
