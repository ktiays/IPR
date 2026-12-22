//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/VibrantColorMatrixFilter.h"
#include <cmath>

namespace ipr {
namespace {
bool finite(const ColorMatrix &value) {
    const float entries[] = {
        value.m11, value.m12, value.m13, value.m14, value.m15,
        value.m21, value.m22, value.m23, value.m24, value.m25,
        value.m31, value.m32, value.m33, value.m34, value.m35,
        value.m41, value.m42, value.m43, value.m44, value.m45,
    };
    for (const float entry : entries) {
        if (!std::isfinite(entry)) {
            return false;
        }
    }
    return true;
}
}

bool VibrantColorMatrixFilter::setColorMatrix(ColorMatrix value) {
    return finite(value) && assign(colorMatrix_, value);
}

bool VibrantColorMatrixFilter::setBackdropAware(bool value) {
    return assign(backdropAware_, value);
}

bool VibrantColorMatrixFilter::setClampLimit(double value) {
    return std::isfinite(value) && value >= 0 && assign(clampLimit_, value);
}

bool VibrantColorMatrixFilter::setPreservesHue(bool value) {
    return assign(preservesHue_, value);
}
} // namespace ipr
