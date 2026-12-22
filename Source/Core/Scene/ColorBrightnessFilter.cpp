//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/ColorBrightnessFilter.h"
#include <cmath>

namespace ipr {
bool ColorBrightnessFilter::setAmount(double value) {
    return std::isfinite(value) && assign(amount_, value);
}
} // namespace ipr
