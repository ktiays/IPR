//
//  Created by ktiays on 2026/11/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/LuminanceCurveMapFilter.h"
#include <cmath>

namespace ipr {

LuminanceCurveMapFilter::LuminanceCurveMapFilter(std::array<double, 4> values, double amount) {
    setValues(values);
    setAmount(amount);
}

bool LuminanceCurveMapFilter::setValues(const std::array<double, 4> &values) {
    for (double entry : values) {
        if (!std::isfinite(entry)) {
            return false;
        }
    }
    return assign(values_, values);
}

bool LuminanceCurveMapFilter::setAmount(double value) {
    if (!std::isfinite(value)) {
        return false;
    }
    return assign(amount_, value);
}

} // namespace ipr
