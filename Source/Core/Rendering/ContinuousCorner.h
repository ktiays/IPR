//
//  Created by ktiays on 2026/12/21.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <algorithm>
#include <cmath>

namespace ipr::rendering {

/// Continuous corner geometry derived from a symmetric curvature-continuous corner composed of a
/// central 50-degree circular arc of radius r_arc = 0.90 * R passing through the nominal circular
/// 45-degree apex (1 - 1 / sqrt(2)) * R, joined to two symmetric 20-degree cubic Bezier shoulders
/// with exact G^2 continuity at the straight edges (kappa = 0) and exact G^3 continuity at the arc
/// joins (kappa = 1 / r_arc, d(kappa)/ds = 0). The resulting closed-form corner-square expansion
/// ratio is E = 1.516390.
///
/// The reciprocal polar radius 1 / rho(t) for t = tan(theta) in [0, 1] is approximated by
/// 1 - t^2 * Q(t) using a constrained least-squares quartic Q(t) preserving:
///   - exact circular 45-degree apex at t = 1: rho(1) = sqrt(2) * (E - (1 - 1 / sqrt(2))) / E,
///   - exact C^1 symmetry at t = 1: 2 * Q(1) + Q'(1) = 0,
///   - exact circular curvature at t = 1: kappa(45 deg) = 1 / r_arc,
///   - strict convexity and non-negative inward offset (y >= 0) over the entire corner.
inline constexpr double kContinuousCornerExpansion = 1.516390;
inline constexpr double kContinuousCornerExpansionUpperBound = kContinuousCornerExpansion * (1.0 + 1e-6);
inline constexpr double kContinuousCornerInset = kContinuousCornerExpansion - 1.0;
inline constexpr double kContinuousCornerInverseExpansion = 1.0 / kContinuousCornerExpansion;
inline constexpr double kContinuousCornerCircularOffset = 1.0 - kContinuousCornerInverseExpansion;
inline constexpr double kContinuousCornerBlendScale = 1.0 / (kContinuousCornerExpansion - 1.0);
inline constexpr double kContinuousCornerBlendOffset =
    kContinuousCornerExpansion / (kContinuousCornerExpansion - 1.0);
inline constexpr double kContinuousCornerBlendHalfOffset = 0.5 * kContinuousCornerBlendOffset;

inline constexpr double kContinuousCornerPolynomial[5] = {
    0.4460091,
    0.3369532,
    -1.9336953,
    1.8142069,
    -0.5398552,
};

inline double continuousCornerPolynomial(double t) {
    return ((((kContinuousCornerPolynomial[4] * t + kContinuousCornerPolynomial[3]) * t +
              kContinuousCornerPolynomial[2]) *
                 t +
             kContinuousCornerPolynomial[1]) *
                t +
            kContinuousCornerPolynomial[0]);
}

inline double continuousCornerCircularBlend(double sideLength, double radiusSum) {
    if (!(radiusSum > 0.0) || !(sideLength >= 0.0)) {
        return 0.0;
    }
    const double ratio = sideLength / radiusSum;
    return std::clamp((kContinuousCornerExpansion - ratio) * kContinuousCornerBlendScale, 0.0, 1.0);
}

inline double continuousCornerCircularBlendForExpandedRadius(double sideLength, double expandedRadius) {
    if (!(expandedRadius > 0.0)) {
        return 0.0;
    }
    return std::clamp(
        kContinuousCornerBlendOffset - kContinuousCornerBlendHalfOffset * sideLength / expandedRadius,
        0.0,
        1.0
    );
}

} // namespace ipr::rendering
