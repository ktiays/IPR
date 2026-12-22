//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <array>
#include <cstdint>

namespace ipr::rendering {

/// Maximum paired bilinear offsets (7 pairs of x, y) and weights (up to 8 floats) for separable passes.
inline constexpr int kSeparableBlurOffsetCount = 14;
inline constexpr int kSeparableBlurWeightCount = 8;
inline constexpr int kSeparableBlurMaxPairs = 7;

/// Standard Gaussian domain expansion in units of sigma (3-sigma covers 99.73% of Gaussian energy).
inline constexpr double kGaussianDomainSigmaFactor = 3.0;

/// Builds a normalized 1-D discrete Gaussian kernel collapsed into paired hardware-bilinear taps.
/// Pair 0 straddles (0, 1); pairs k >= 1 merge texels (2k, 2k + 1). Tail pairs below the 10-bit
/// visibility floor are pruned and the retained pairs are renormalized proportionally so the
/// one-sided weights sum to 0.5 (exact unit DC gain). Writes interleaved (x, y) offsets into
/// `offsets` and one-sided weights into `weights`, returning the active pair count in [1, maxPairs].
int separableGaussianKernel(
    float variance,
    int maxPairs,
    bool horizontal,
    float *offsets,
    float *weights
);

/// Nyquist-optimal Gaussian prefilter tables (sigma_out = 1.0 output texel) for 2x and 4x
/// separable downsampling, collapsed into bilinear sample pairs around center texel 0.
/// Offset tables interleave (0, o): vertical passes read from index 0, horizontal passes from index 1.
const std::array<float, 13> &downsampleBlur4Offsets();
const std::array<float, 8> &downsampleBlur4Weights();
const std::array<float, 7> &downsampleBlur2Offsets();
const std::array<float, 4> &downsampleBlur2Weights();

/// Variance removed by each Nyquist-prefiltered downsample step (sigma_out = 1.0 => -1.0 texel^2).
inline constexpr double kPrefilteredTwoDecrement = -1.0;
inline constexpr double kPrefilteredFourDecrement = -1.0;

/// Power-of-two downsample factor suggested for a given Gaussian variance under standard or low quality.
uint32_t blurDownsampleAlignment(double variance, bool lowQuality);

/// Gaussian shadow reach in multiples of shadow radius for an 8-bit visibility threshold (1 / 255),
/// clamped to the [-2, 2] normalized CDF support.
double gaussianExpansionFactor(double amount);

} // namespace ipr::rendering
