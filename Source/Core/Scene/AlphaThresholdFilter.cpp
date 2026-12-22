//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/AlphaThresholdFilter.h"
#include <algorithm>
#include <cmath>

namespace ipr {
namespace {
bool finite(Color value) {
    return std::isfinite(value.red) && std::isfinite(value.green) && std::isfinite(value.blue) && std::isfinite(value.alpha);
}

Color clampedColor(Color value) {
    value.red = std::clamp(value.red, 0.0f, 1.0f);
    value.green = std::clamp(value.green, 0.0f, 1.0f);
    value.blue = std::clamp(value.blue, 0.0f, 1.0f);
    value.alpha = std::clamp(value.alpha, 0.0f, 1.0f);
    return value;
}
}

bool AlphaThresholdFilter::setAmount(double value) {
    return std::isfinite(value) && assign(amount_, value);
}

bool AlphaThresholdFilter::setColor(Color value) {
    return finite(value) && assign(color_, clampedColor(value));
}
} // namespace ipr
