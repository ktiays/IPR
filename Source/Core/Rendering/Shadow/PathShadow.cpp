//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/Shadow/PathShadow.h"
#include "Rendering/Shadow/Compression.h"
#include "Rendering/Shadow/ScanConverter.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace ipr::rendering {

Point PathShadowRaster::pixelCoordinate(Point point) const {
    double x = point.x;
    double y = point.y;
    for (const auto &interval : horizontalIntervals) {
        x -= std::clamp(point.x - interval.start, 0.0, interval.end - interval.start);
    }
    for (const auto &interval : verticalIntervals) {
        y -= std::clamp(point.y - interval.start, 0.0, interval.end - interval.start);
    }
    return {x * scale - originX, y * scale - originY};
}

std::optional<Rect> shadowPathBounds(const Path &path) {
    double minX = INFINITY;
    double minY = INFINITY;
    double maxX = -INFINITY;
    double maxY = -INFINITY;
    bool finite = true;
    path.enumerateElements([&](path::Verb, const path::Vec2 *points, size_t count) {
        for (size_t index = 0; index < count; ++index) {
            finite = finite && std::isfinite(points[index].x) && std::isfinite(points[index].y);
            minX = std::min(minX, points[index].x);
            minY = std::min(minY, points[index].y);
            maxX = std::max(maxX, points[index].x);
            maxY = std::max(maxY, points[index].y);
        }
        return finite;
    });
    if (!finite || !std::isfinite(minX) || maxX <= minX || maxY <= minY) {
        return std::nullopt;
    }
    minX = std::floor(minX) - 1;
    minY = std::floor(minY) - 1;
    maxX = std::ceil(maxX) + 1;
    maxY = std::ceil(maxY) + 1;
    return Rect{minX, minY, maxX - minX, maxY - minY};
}

std::optional<PathShadowRaster>
rasterizeShadowPath(const Path &path, double radius, double contentsScale, bool punchout) {
    if (path.empty() || !std::isfinite(radius) || !std::isfinite(contentsScale) || contentsScale <= 0) {
        return std::nullopt;
    }
    const auto bounds = shadowPathBounds(path);
    if (!bounds) {
        return std::nullopt;
    }
    const double minX = bounds->origin.x;
    const double minY = bounds->origin.y;
    double maxX = minX + bounds->size.width;
    double maxY = minY + bounds->size.height;
    double scale = contentsScale;
    double sigma = radius * scale;
    if (!std::isfinite(sigma)) {
        return std::nullopt;
    }
    const double limit = sigma > 8 ? 8 : sigma > 4 ? 4 : 2;
    while (!punchout && sigma > limit) {
        sigma *= .5;
        scale *= .5;
    }
    constexpr double kShadowReachSigmas = 3.0;
    const float rasterSigma = static_cast<float>(sigma);
    const double margin = rasterSigma <= 0.6f ? 0.0 : std::ceil(static_cast<float>(rasterSigma * kShadowReachSigmas) + 0.5f);
    const shadow::Compression compression(path, std::ceil(static_cast<float>(margin / scale)) + 1);
    maxX = compression.map(maxX, 0);
    maxY = compression.map(maxY, 1);
    const double originX = std::floor(minX * scale) - margin;
    const double originY = std::floor(minY * scale) - margin;
    const double width = std::ceil(maxX * scale) - originX + 2 * margin;
    const double height = std::ceil(maxY * scale) - originY + 2 * margin;
    constexpr double kIntegerMinimum = std::numeric_limits<int>::min();
    constexpr double kIntegerMaximum = std::numeric_limits<int>::max();
    constexpr size_t kByteLimit = 0x1000000;
    if (!std::isfinite(width) || !std::isfinite(height) || width <= 0 || height <= 0 || width > kByteLimit ||
        height > kByteLimit || originX < kIntegerMinimum || originY < kIntegerMinimum ||
        originX + width > kIntegerMaximum || originY + height > kIntegerMaximum) {
        return std::nullopt;
    }
    const size_t rowBytes = (static_cast<size_t>(width) + 63) & ~size_t(63);
    if (rowBytes > kByteLimit / static_cast<size_t>(height)) {
        return std::nullopt;
    }
    PathShadowRaster result;
    result.width = static_cast<int>(width);
    result.height = static_cast<int>(height);
    result.originX = static_cast<int>(originX);
    result.originY = static_cast<int>(originY);
    result.scale = scale;
    result.punchout = punchout;
    double reduction = 1;
    while (sigma > limit) {
        sigma *= .5;
        reduction *= .5;
    }
    result.sigma = static_cast<float>(sigma);
    result.blurredWidth = static_cast<int>(width * reduction);
    result.blurredHeight = static_cast<int>(height * reduction);
    if (result.blurredWidth <= 0 || result.blurredHeight <= 0) {
        return std::nullopt;
    }
    for (const auto &interval : compression.intervals(0)) {
        result.horizontalIntervals.push_back({interval.low, interval.high});
    }
    for (const auto &interval : compression.intervals(1)) {
        result.verticalIntervals.push_back({interval.low, interval.high});
    }
    auto compressed = compression.mapPath(path);
    compressed.applyTransform(scale, 0, 0, scale, 0, 0);
    shadow::ScanConverter converter;
    converter.addPath(compressed);
    result.pixels = converter.renderMask(result.width, result.height, result.originX, result.originY);
    return result;
}

std::vector<float> shadowGaussianKernel(float sigma) {
    if (!std::isfinite(sigma) || sigma <= 0.6f || sigma > 8.0f) {
        return {};
    }
    const int reach = static_cast<int>(std::ceil(sigma * 3.0f));
    const double invTwoSigmaSq = -0.5 / (static_cast<double>(sigma) * static_cast<double>(sigma));
    std::vector<double> halfWeights(static_cast<size_t>(reach + 1));
    double total = 0.0;
    for (int index = 0; index <= reach; ++index) {
        halfWeights[static_cast<size_t>(index)] = std::exp(static_cast<double>(index * index) * invTwoSigmaSq);
        total += halfWeights[static_cast<size_t>(index)] * (index == 0 ? 1.0 : 2.0);
    }
    std::vector<float> kernel(static_cast<size_t>(reach * 2 + 1));
    const double invTotal = 1.0 / total;
    for (int index = -reach; index <= reach; ++index) {
        kernel[static_cast<size_t>(index + reach)] =
            static_cast<float>(halfWeights[static_cast<size_t>(std::abs(index))] * invTotal);
    }
    return kernel;
}

} // namespace ipr::rendering
