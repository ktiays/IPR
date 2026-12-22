//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/OpacityPairFilter.h"
#include <algorithm>
#include <cmath>

namespace ipr {
bool OpacityPairFilter::setAmount(double value) {
    return std::isfinite(value) && assign(amount_, std::clamp(value, 0.0, 1.0));
}
} // namespace ipr
