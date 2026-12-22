//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/Shadow/PathShadowMask.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace ipr::rendering {
namespace {

constexpr double kLanczosLobes = 3.0;

double lanczos3(double x) {
    const double ax = std::fabs(x);
    if (ax >= kLanczosLobes) {
        return 0.0;
    }
    if (ax < 1e-7) {
        return 1.0;
    }
    const double piX = std::numbers::pi * ax;
    return (kLanczosLobes * std::sin(piX) * std::sin(piX / kLanczosLobes)) / (piX * piX);
}

uint8_t quantizeChannel(float value) {
    const float clamped = std::clamp(value, 0.0f, 255.0f);
    return static_cast<uint8_t>(std::lround(clamped));
}

struct AxisTapSpan {
    int first = 0;
    int count = 0;
    size_t offset = 0;
};

struct AxisResampler {
    std::vector<AxisTapSpan> taps;
    std::vector<float> weights;
};

AxisResampler buildLanczosAxis(int sourceSize, int targetSize) {
    AxisResampler resampler;
    resampler.taps.resize(static_cast<size_t>(targetSize));
    const double scale = static_cast<double>(targetSize) / static_cast<double>(sourceSize);
    const double invScale = static_cast<double>(sourceSize) / static_cast<double>(targetSize);
    const double filterScale = std::min(scale, 1.0);
    const double support = kLanczosLobes / filterScale;

    for (int dst = 0; dst < targetSize; ++dst) {
        const double center = (static_cast<double>(dst) + 0.5) * invScale - 0.5;
        const int first = static_cast<int>(std::floor(center - support)) + 1;
        const int last = static_cast<int>(std::ceil(center + support)) - 1;
        const int count = std::max(last - first + 1, 1);

        AxisTapSpan entry;
        entry.first = first;
        entry.count = count;
        entry.offset = resampler.weights.size();

        double weightSum = 0.0;
        const size_t base = resampler.weights.size();
        resampler.weights.resize(base + static_cast<size_t>(count));
        for (int index = 0; index < count; ++index) {
            const double w = lanczos3((static_cast<double>(first + index) - center) * filterScale);
            resampler.weights[base + static_cast<size_t>(index)] = static_cast<float>(w);
            weightSum += w;
        }
        if (std::fabs(weightSum) > 1e-12) {
            const float invSum = static_cast<float>(1.0 / weightSum);
            for (int index = 0; index < count; ++index) {
                resampler.weights[base + static_cast<size_t>(index)] *= invSum;
            }
        } else {
            resampler.weights[base] = 1.0f;
        }
        resampler.taps[static_cast<size_t>(dst)] = entry;
    }
    return resampler;
}

} // namespace

std::vector<uint8_t> resampleShadowMask(
    const std::vector<uint8_t> &pixels,
    int width,
    int height,
    int targetWidth,
    int targetHeight
) {
    if (width <= 0 || height <= 0 || targetWidth <= 0 || targetHeight <= 0 ||
        pixels.size() != static_cast<size_t>(width) * static_cast<size_t>(height)) {
        return {};
    }
    if (width == targetWidth && height == targetHeight) {
        return pixels;
    }

    const AxisResampler horizontal = buildLanczosAxis(width, targetWidth);
    std::vector<float> intermediate(static_cast<size_t>(targetWidth) * static_cast<size_t>(height));
    for (int row = 0; row < height; ++row) {
        const uint8_t *srcRow = pixels.data() + static_cast<size_t>(row) * static_cast<size_t>(width);
        float *dstRow = intermediate.data() + static_cast<size_t>(row) * static_cast<size_t>(targetWidth);
        for (int column = 0; column < targetWidth; ++column) {
            const AxisTapSpan &entry = horizontal.taps[static_cast<size_t>(column)];
            const float *weights = horizontal.weights.data() + entry.offset;
            float sum = 0.0f;
            for (int tap = 0; tap < entry.count; ++tap) {
                const int sampleColumn = std::clamp(entry.first + tap, 0, width - 1);
                sum += weights[tap] * static_cast<float>(srcRow[sampleColumn]);
            }
            dstRow[column] = sum;
        }
    }

    const AxisResampler vertical = buildLanczosAxis(height, targetHeight);
    std::vector<uint8_t> output(static_cast<size_t>(targetWidth) * static_cast<size_t>(targetHeight));
    std::vector<float> rowBuffer(static_cast<size_t>(targetWidth));
    for (int row = 0; row < targetHeight; ++row) {
        const AxisTapSpan &entry = vertical.taps[static_cast<size_t>(row)];
        const float *weights = vertical.weights.data() + entry.offset;
        std::fill(rowBuffer.begin(), rowBuffer.end(), 0.0f);
        for (int tap = 0; tap < entry.count; ++tap) {
            const int sampleRow = std::clamp(entry.first + tap, 0, height - 1);
            const float *srcRow =
                intermediate.data() + static_cast<size_t>(sampleRow) * static_cast<size_t>(targetWidth);
            const float weight = weights[tap];
            for (int column = 0; column < targetWidth; ++column) {
                rowBuffer[static_cast<size_t>(column)] += weight * srcRow[column];
            }
        }
        uint8_t *dstRow = output.data() + static_cast<size_t>(row) * static_cast<size_t>(targetWidth);
        for (int column = 0; column < targetWidth; ++column) {
            dstRow[column] = quantizeChannel(rowBuffer[static_cast<size_t>(column)]);
        }
    }
    return output;
}

void convolveShadowMask(std::vector<uint8_t> &mask, int width, int height, const std::vector<float> &kernel) {
    if (kernel.empty() || width <= 0 || height <= 0 ||
        mask.size() != static_cast<size_t>(width) * static_cast<size_t>(height)) {
        return;
    }
    const int reach = static_cast<int>(kernel.size() / 2);
    std::vector<float> horizontal(mask.size());
    for (int row = 0; row < height; ++row) {
        const uint8_t *srcRow = mask.data() + static_cast<size_t>(row) * static_cast<size_t>(width);
        float *dstRow = horizontal.data() + static_cast<size_t>(row) * static_cast<size_t>(width);
        for (int column = 0; column < width; ++column) {
            float sum = 0.0f;
            for (int tap = -reach; tap <= reach; ++tap) {
                const int sourceColumn = column + tap;
                if (sourceColumn >= 0 && sourceColumn < width) {
                    sum += kernel[static_cast<size_t>(tap + reach)] * static_cast<float>(srcRow[sourceColumn]);
                }
            }
            dstRow[column] = sum;
        }
    }
    for (int row = 0; row < height; ++row) {
        uint8_t *dstRow = mask.data() + static_cast<size_t>(row) * static_cast<size_t>(width);
        for (int column = 0; column < width; ++column) {
            float sum = 0.0f;
            for (int tap = -reach; tap <= reach; ++tap) {
                const int sourceRow = row + tap;
                if (sourceRow >= 0 && sourceRow < height) {
                    sum += kernel[static_cast<size_t>(tap + reach)] *
                           horizontal[static_cast<size_t>(sourceRow) * static_cast<size_t>(width) +
                                      static_cast<size_t>(column)];
                }
            }
            dstRow[column] = quantizeChannel(sum);
        }
    }
}

std::vector<uint8_t> blurredPathShadowMask(const PathShadowRaster &raster) {
    if (raster.width <= 0 || raster.height <= 0 ||
        raster.pixels.size() != static_cast<size_t>(raster.width) * static_cast<size_t>(raster.height) ||
        raster.blurredWidth <= 0 || raster.blurredHeight <= 0 || raster.blurredWidth > raster.width ||
        raster.blurredHeight > raster.height) {
        return {};
    }
    const int width = raster.blurredWidth;
    const int height = raster.blurredHeight;
    std::vector<uint8_t> mask =
        (width != raster.width || height != raster.height)
            ? resampleShadowMask(raster.pixels, raster.width, raster.height, width, height)
            : raster.pixels;
    if (mask.empty()) {
        return {};
    }
    convolveShadowMask(mask, width, height, shadowGaussianKernel(raster.sigma));
    return mask;
}

} // namespace ipr::rendering
