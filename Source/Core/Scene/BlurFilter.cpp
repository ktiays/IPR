//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/BlurFilter.h"
#include <algorithm>
#include <cmath>

namespace ipr {
namespace {
Rect expandedBounds(Rect bounds, double reach) {
    if (std::isinf(bounds.origin.x) || std::isinf(bounds.origin.y)) {
        return bounds;
    }
    const double x = std::min(bounds.origin.x, bounds.origin.x + bounds.size.width);
    const double y = std::min(bounds.origin.y, bounds.origin.y + bounds.size.height);
    return {x - reach, y - reach, std::fabs(bounds.size.width) + 2 * reach, std::fabs(bounds.size.height) + 2 * reach};
}
}

bool BlurFilter::setInputBounds(std::optional<Rect> value) {
    if (value && !(std::isfinite(value->origin.x) && std::isfinite(value->origin.y) &&
                   std::isfinite(value->size.width) && std::isfinite(value->size.height))) {
        return false;
    }
    return assign(inputBounds_, value);
}

double BlurFilter::inputMargin() const {
    return 3.0 * std::max<double>(0, radius_);
}

double BlurFilter::regionOfInterestOutset() const {
    return 3.0 * std::max<double>(0, radius_);
}

Rect BlurFilter::outputBounds(Rect inputBounds) const {
    return expandedBounds(inputBounds, regionOfInterestOutset());
}
} // namespace ipr
