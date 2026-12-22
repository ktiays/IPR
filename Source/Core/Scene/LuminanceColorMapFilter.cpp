//
//  Created by ktiays on 2026/11/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/LuminanceColorMapFilter.h"
#include <cmath>
#include <utility>

namespace ipr {

bool LuminanceColorMapFilter::resolveOwningThreadInputs() {
    return resolveOwningThreadImageSource(colorMap_);
}

bool LuminanceColorMapFilter::setColorMap(std::shared_ptr<const ImageSource> value) {
    return assign(colorMap_, std::move(value));
}

bool LuminanceColorMapFilter::setAmount(double value) {
    if (!std::isfinite(value)) {
        return false;
    }
    return assign(amount_, value);
}

bool LuminanceColorMapFilter::setOverlayOpacity(double value) {
    if (!std::isfinite(value)) {
        return false;
    }
    return assign(overlayOpacity_, value);
}

bool LuminanceColorMapFilter::setAddWhite(double value) {
    if (!std::isfinite(value)) {
        return false;
    }
    return assign(addWhite_, value);
}

bool LuminanceColorMapFilter::setAddColor(std::optional<Color> value) {
    if (value.has_value()) {
        if (!std::isfinite(value->red) || !std::isfinite(value->green) || !std::isfinite(value->blue) || !std::isfinite(value->alpha)) {
            return false;
        }
    }
    return assign(addColor_, value);
}

} // namespace ipr
