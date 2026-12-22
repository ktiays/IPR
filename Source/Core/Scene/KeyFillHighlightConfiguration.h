//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Color.h"
#include <cmath>

namespace ipr {

/// Straight RGBA; distances use points and angles use radians.
struct HighlightLight {
    Color color = {1, 1, 1, 1};
    double height = 20;
    double angle = 0;
    double spread = 3.141592653589793;
    double amount = 0.5;
    double heightScale = 1;
    double heightOffset = 0;
    double spreadScale = 1;
    double spreadOffset = 0;
    bool operator==(const HighlightLight &) const = default;
};

struct HighlightDiffuse {
    double heightScale = 0;
    double amountScale = 0;
    double spreadScale = 0;
    bool operator==(const HighlightDiffuse &) const = default;
};

/// Explicit SDR glass background stroke-response parameters.
/// Two opposite lobes control local face response independently of the highlight.
/// Each straight channel c is scaled by 1 + colorBias * response * (3 - 2c).
struct GlassHighlightResponse {
    double amount = 0;
    double height = 0.5333333333333333;
    double angle = 1.5707963267948966;
    double spread = 1.850049007113989;
    double offset = -0.5333333333333333;
    double colorBias = -0.3;
    // Retained for source compatibility; non-stroke radial mix uses 0.75. This field has no rendering effect.
    double curvature = 0.75;

    bool strokeMode() const {
        const float floatOffset = static_cast<float>(offset);
        return std::abs(static_cast<float>(height) + floatOffset) < 0.001 && floatOffset < 0;
    }

    bool operator==(const GlassHighlightResponse &) const = default;
};

} // namespace ipr
