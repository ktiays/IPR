//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/BlurKernel.h"
#include <algorithm>
#include <cmath>

namespace ipr::rendering {

namespace {

// 10-bit tail pruning threshold for separable Gaussian bilinear pairs.
constexpr double kTailWeightThreshold = 1e-3;

template <size_t PairCount, size_t WeightCount>
struct PrefilterKernel {
    std::array<float, PairCount * 2 + 1> offsets{};
    std::array<float, WeightCount> weights{};
};

/// Evaluates a normalized 1-D discrete Gaussian at half-texel offsets (+-0.5, +-(1.5, 2.5), ...)
/// and merges adjacent texels into bilinear sample pairs (offset, weight).
template <size_t PairCount, size_t WeightCount>
PrefilterKernel<PairCount, WeightCount> buildPrefilterKernel(double sigma) {
    const double invTwoVariance = -0.5 / (sigma * sigma);
    const double centerHalfWeight = std::exp(0.25 * invTwoVariance);

    std::array<double, PairCount> pairOffsets{};
    std::array<double, PairCount> pairWeights{};
    double total = 2.0 * centerHalfWeight;
    for (size_t k = 0; k < PairCount; ++k) {
        const double inner = 2.0 * static_cast<double>(k + 1) - 0.5;
        const double outer = inner + 1.0;
        const double wInner = std::exp(inner * inner * invTwoVariance);
        const double wOuter = std::exp(outer * outer * invTwoVariance);
        const double combined = wInner + wOuter;
        pairWeights[k] = combined;
        pairOffsets[k] = (inner * wInner + outer * wOuter) / combined;
        total += 2.0 * combined;
    }

    PrefilterKernel<PairCount, WeightCount> kernel{};
    kernel.weights[0] = static_cast<float>((2.0 * centerHalfWeight) / total);
    for (size_t k = 0; k < PairCount; ++k) {
        kernel.offsets[2 * k + 1] = static_cast<float>(pairOffsets[k]);
        kernel.weights[k + 1] = static_cast<float>(pairWeights[k] / total);
    }
    return kernel;
}

// Nyquist prefilter for 4x decimation: sigma_in = 4.0 input texels (sigma_out = 1.0).
const PrefilterKernel<6, 8> &prefilterBlur4() {
    static const auto kKernel = buildPrefilterKernel<6, 8>(4.0);
    return kKernel;
}

// Nyquist prefilter for 2x decimation: sigma_in = 2.0 input texels (sigma_out = 1.0).
const PrefilterKernel<3, 4> &prefilterBlur2() {
    static const auto kKernel = buildPrefilterKernel<3, 4>(2.0);
    return kKernel;
}

} // namespace

const std::array<float, 13> &downsampleBlur4Offsets() {
    return prefilterBlur4().offsets;
}

const std::array<float, 8> &downsampleBlur4Weights() {
    return prefilterBlur4().weights;
}

const std::array<float, 7> &downsampleBlur2Offsets() {
    return prefilterBlur2().offsets;
}

const std::array<float, 4> &downsampleBlur2Weights() {
    return prefilterBlur2().weights;
}

int separableGaussianKernel(
    float variance,
    int maxPairs,
    bool horizontal,
    float *offsets,
    float *weights
) {
    std::fill(offsets, offsets + kSeparableBlurOffsetCount, 0.0f);
    std::fill(weights, weights + kSeparableBlurWeightCount, 0.0f);

    const int pairCap = std::clamp(maxPairs, 1, kSeparableBlurMaxPairs);
    const double safeVariance = std::max(static_cast<double>(variance), 1e-6);
    const double invTwoVariance = -0.5 / safeVariance;

    std::array<double, kSeparableBlurMaxPairs> pairOffsets{};
    std::array<double, kSeparableBlurMaxPairs> pairWeights{};

    // Pair 0 merges half of tap 0 with tap 1 so symmetric (-o0, +o0) yields w0 * c(0) + w1 * (c(-1) + c(+1)).
    const double w0Half = 0.5;
    const double w1 = std::exp(invTwoVariance);
    pairWeights[0] = w0Half + w1;
    pairOffsets[0] = w1 / pairWeights[0];

    int activePairs = 1;
    double halfSum = pairWeights[0];
    for (int pair = 1; pair < pairCap; ++pair) {
        const double dEven = static_cast<double>(2 * pair);
        const double dOdd = dEven + 1.0;
        const double wEven = std::exp(dEven * dEven * invTwoVariance);
        const double wOdd = std::exp(dOdd * dOdd * invTwoVariance);
        const double combined = wEven + wOdd;
        if (combined / (2.0 * (halfSum + combined)) < kTailWeightThreshold) {
            break;
        }
        pairOffsets[static_cast<size_t>(pair)] = dEven + wOdd / combined;
        pairWeights[static_cast<size_t>(pair)] = combined;
        halfSum += combined;
        activePairs = pair + 1;
    }

    const double scale = 0.5 / halfSum;
    for (int pair = 0; pair < activePairs; ++pair) {
        const float offset = static_cast<float>(pairOffsets[static_cast<size_t>(pair)]);
        offsets[2 * pair] = horizontal ? offset : 0.0f;
        offsets[2 * pair + 1] = horizontal ? 0.0f : offset;
        weights[pair] = static_cast<float>(pairWeights[static_cast<size_t>(pair)] * scale);
    }
    return activePairs;
}

uint32_t blurDownsampleAlignment(double variance, bool lowQuality) {
    if (!(variance > 0.0) || !std::isfinite(variance)) {
        return 0;
    }
    const double sigma = std::sqrt(variance);
    const double eightThreshold = lowQuality ? 16.0 : 24.0;
    const double fourThreshold = lowQuality ? 6.0 : 10.0;
    const double twoThreshold = lowQuality ? 3.0 : 4.0;
    if (sigma > eightThreshold) {
        return 8;
    }
    if (sigma > fourThreshold) {
        return 4;
    }
    if (sigma > twoThreshold) {
        return 2;
    }
    return 0;
}

double gaussianExpansionFactor(double amount) {
    constexpr double kVisibilityThreshold = 1.0 / 255.0;
    if (!std::isfinite(amount) || !(amount > kVisibilityThreshold)) {
        return 0.0;
    }
    const double clamped = std::clamp(amount, kVisibilityThreshold, 1.0);
    return std::min(2.0, std::sqrt(std::max(0.0, std::log(clamped / kVisibilityThreshold))));
}

} // namespace ipr::rendering
