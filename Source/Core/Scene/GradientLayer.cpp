//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/GradientLayer.h"

namespace ipr {

std::shared_ptr<Layer> GradientLayer::makeRenderCopy() const {
    return std::shared_ptr<Layer>(new GradientLayer(RenderCopy{renderID()}));
}

void GradientLayer::copyRenderState(const Layer &source) {
    Layer::copyRenderState(source);
    const auto &gradient = static_cast<const GradientLayer &>(source);
    setType(gradient.type_);
    setColors(gradient.colors_);
    setLocations(gradient.locations_);
    setInterpolations(gradient.interpolations_);
    setStartPoint(gradient.startPoint_);
    setEndPoint(gradient.endPoint_);
    setPremultiplied(gradient.premultiplied_);
    setNoiseScale(gradient.noiseScale_);
}

bool GradientLayer::setType(GradientType type) {
    return assign(type_, type, LayerChange::Content);
}

bool GradientLayer::setColors(std::vector<Color> colors) {
    if (colors_ == colors) {
        return false;
    }
    colors_ = std::move(colors);
    colorMapDidChange();
    return true;
}

bool GradientLayer::setLocations(std::optional<std::vector<double>> locations) {
    if (locations_ == locations) {
        return false;
    }
    locations_ = std::move(locations);
    colorMapDidChange();
    return true;
}

bool GradientLayer::setInterpolations(std::optional<std::vector<GradientInterpolation>> interpolations) {
    if (interpolations_ == interpolations) {
        return false;
    }
    interpolations_ = std::move(interpolations);
    colorMapDidChange();
    return true;
}

bool GradientLayer::setStartPoint(Point point) {
    return assign(startPoint_, point, LayerChange::Content);
}

bool GradientLayer::setEndPoint(Point point) {
    return assign(endPoint_, point, LayerChange::Content);
}

bool GradientLayer::setPremultiplied(bool premultiplied) {
    if (premultiplied_ == premultiplied) {
        return false;
    }
    premultiplied_ = premultiplied;
    colorMapDidChange();
    return true;
}

bool GradientLayer::setNoiseScale(float scale) {
    return assign(noiseScale_, scale, LayerChange::Content);
}

bool GradientLayer::isOpaque() const {
    for (const auto &color : colors_) {
        if (color.alpha < 1.0f) {
            return false;
        }
    }
    return true;
}

bool GradientLayer::isUniform() const {
    if (colors_.empty()) {
        return false;
    }
    // Compare components in float precision so NaN components compare unequal.
    const Color &first = colors_.front();
    for (const auto &color : colors_) {
        if (!(color.red == first.red) || !(color.green == first.green) || !(color.blue == first.blue) ||
            !(color.alpha == first.alpha)) {
            return false;
        }
    }
    return true;
}

void GradientLayer::colorMapDidChange() {
    ++colorMapRevision_;
    didChange(LayerChange::Content);
}

} // namespace ipr
