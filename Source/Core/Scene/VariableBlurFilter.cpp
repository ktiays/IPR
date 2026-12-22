//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/VariableBlurFilter.h"
#include <algorithm>
#include <cmath>

namespace ipr {
bool VariableBlurFilter::setRadius(double value) {
    return std::isfinite(value) && assign(radius_, std::max(0.0, value));
}

bool VariableBlurFilter::setMask(std::shared_ptr<Layer> value) {
    return assign(mask_, std::move(value));
}

bool VariableBlurFilter::setNormalizesEdges(bool value) {
    return assign(normalizesEdges_, value);
}

bool VariableBlurFilter::setFade(bool value) {
    return assign(fade_, value);
}

bool VariableBlurFilter::setFillRadius(double value) {
    return std::isfinite(value) && assign(fillRadius_, std::max(0.0, value));
}

bool VariableBlurFilter::setFillLightenOpacity(double value) {
    return std::isfinite(value) && assign(fillLightenOpacity_, std::clamp(value, 0.0, 1.0));
}

bool VariableBlurFilter::setFillDarkenOpacity(double value) {
    return std::isfinite(value) && assign(fillDarkenOpacity_, std::clamp(value, 0.0, 1.0));
}

bool VariableBlurFilter::setFillNormalOpacity(double value) {
    return std::isfinite(value) && assign(fillNormalOpacity_, std::clamp(value, 0.0, 1.0));
}

bool VariableBlurFilter::setFillMask(std::shared_ptr<Layer> value) {
    return assign(fillMask_, std::move(value));
}
} // namespace ipr
