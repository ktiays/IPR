//
//  Created by ktiays on 2026/9/20.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <array>
#include <cmath>
#include <limits>

namespace ipr {

/// Physical corner order: top-left, bottom-left, bottom-right, top-right.
struct CornerRadii {
    double topLeft = 0;
    double bottomLeft = 0;
    double bottomRight = 0;
    double topRight = 0;

    bool operator==(const CornerRadii &) const = default;
    std::array<double, 4> values() const {
        return {topLeft, bottomLeft, bottomRight, topRight};
    }
    bool isValid() const {
        for (double radius : values()) {
            if (!std::isfinite(radius) || radius < 0) {
                return false;
            }
        }
        return true;
    }
    bool hasRoundedCorners() const {
        return topLeft > 0 || bottomLeft > 0 || bottomRight > 0 || topRight > 0;
    }
    /// NaN means there is no single radius; the requested values are compared.
    double uniformRadius() const {
        return topLeft == bottomLeft && topLeft == bottomRight && topLeft == topRight
            ? topLeft : std::numeric_limits<double>::quiet_NaN();
    }
};

} // namespace ipr
