//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace ipr::rendering {

inline constexpr size_t kShadowGaussianSize = 32;
inline constexpr size_t kShadowGaussianLevelCount = 6;
inline constexpr size_t kShadowGaussianByteCount =
    32 * 32 + 16 * 16 + 8 * 8 + 4 * 4 + 2 * 2 + 1;

/// Evaluates the separable 2-D Gaussian cumulative distribution lookup pyramid (32 x 32 down to 1 x 1)
/// covering [-3.0 sigma, +3.0 sigma] per axis, with boundary texels pinned to exact 1 and 0 for clamped
/// sampling and higher mip levels computed by 2 x 2 box averaging.
inline const std::array<uint8_t, kShadowGaussianByteCount> &shadowGaussianLevels() {
    static const std::array<uint8_t, kShadowGaussianByteCount> kLevels = [] {
        constexpr double kHalfSpanSigma = 3.0;
        constexpr double kInvSqrt2 = std::numbers::sqrt2 * 0.5;

        std::array<double, kShadowGaussianSize> profile{};
        for (size_t i = 0; i < kShadowGaussianSize; ++i) {
            if (i == 0) {
                profile[i] = 1.0;
            } else if (i + 1 == kShadowGaussianSize) {
                profile[i] = 0.0;
            } else {
                const double u = (static_cast<double>(i) + 0.5) / static_cast<double>(kShadowGaussianSize);
                const double z = (u - 0.5) * 2.0 * kHalfSpanSigma;
                profile[i] = 0.5 * std::erfc(z * kInvSqrt2);
            }
        }

        std::array<uint8_t, kShadowGaussianByteCount> levels{};
        std::array<double, kShadowGaussianSize * kShadowGaussianSize> current{};
        for (size_t y = 0; y < kShadowGaussianSize; ++y) {
            for (size_t x = 0; x < kShadowGaussianSize; ++x) {
                const double value = profile[x] * profile[y];
                current[y * kShadowGaussianSize + x] = value;
                levels[y * kShadowGaussianSize + x] =
                    static_cast<uint8_t>(std::clamp(std::lround(value * 255.0), 0l, 255l));
            }
        }

        size_t offset = kShadowGaussianSize * kShadowGaussianSize;
        size_t side = kShadowGaussianSize;
        for (size_t level = 1; level < kShadowGaussianLevelCount; ++level) {
            const size_t nextSide = side >> 1;
            std::array<double, kShadowGaussianSize * kShadowGaussianSize> next{};
            for (size_t y = 0; y < nextSide; ++y) {
                for (size_t x = 0; x < nextSide; ++x) {
                    const double avg = 0.25 * (
                        current[(2 * y) * side + (2 * x)] +
                        current[(2 * y) * side + (2 * x + 1)] +
                        current[(2 * y + 1) * side + (2 * x)] +
                        current[(2 * y + 1) * side + (2 * x + 1)]
                    );
                    next[y * nextSide + x] = avg;
                    levels[offset + y * nextSide + x] =
                        static_cast<uint8_t>(std::clamp(std::lround(avg * 255.0), 0l, 255l));
                }
            }
            current = next;
            offset += nextSide * nextSide;
            side = nextSide;
        }
        return levels;
    }();
    return kLevels;
}

} // namespace ipr::rendering
