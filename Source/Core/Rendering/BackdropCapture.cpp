//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/BackdropCapture.h"
#include "Rendering/BackdropUpdate.h"
#include "Rendering/FilterChain.h"
#include "Rendering/GaussianBlurRender.h"
#include "Rendering/ProjectedClipGeometry.h"
#include "Rendering/RectGeometry.h"
#include "Scene/BlurFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/VariableBlurFilter.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace ipr::rendering {

namespace {

constexpr double kMaxRasterDimension = static_cast<double>((1u << 30) - 4u);
constexpr double kMaxFiniteDimension = std::numeric_limits<double>::max();

bool hasArea(const PixelBounds &bounds) {
    return std::min(bounds.width, bounds.height) >= 1;
}

/// A point of a layer through a homogeneous transform.
std::array<double, 2> applied(const ProjectionMatrix &m, double x, double y) {
    const double w = m[2] * x + m[5] * y + m[8];
    return {(m[0] * x + m[3] * y + m[6]) / w, (m[1] * x + m[4] * y + m[7]) / w};
}

/// Intersect a rectangle with pixel bounds in double precision.
std::optional<Rect> intersectedRect(const Rect &rect, const PixelBounds &bounds) {
    const double x0 = std::max(rect.origin.x, (double)bounds.x);
    const double y0 = std::max(rect.origin.y, (double)bounds.y);
    const double x1 = std::min(rect.origin.x + rect.size.width, (double)bounds.x + bounds.width);
    const double y1 = std::min(rect.origin.y + rect.size.height, (double)bounds.y + bounds.height);
    if (!(x1 > x0) || !(y1 > y0)) {
        return std::nullopt;
    }
    return Rect{x0, y0, x1 - x0, y1 - y0};
}

/// The filter chain's maximum backdrop displacement, scaled along each axis.
std::array<float, 2> displacementEdgeExtent(const Filter &filter, std::array<double, 2> axisScale) {
    double extent = 0;
    if (const auto *glass = dynamic_cast<const GlassBackgroundFilter *>(&filter)) {
        extent = (float)glassFilterMaxDisplacement(glass->inputs());
    } else if (const auto *map = dynamic_cast<const DisplacementMapFilter *>(&filter)) {
        extent = (float)std::fabs(map->amount());
    }
    return {(float)axisScale[0] * (float)extent, (float)axisScale[1] * (float)extent};
}

bool isDisplacementFilter(const Filter &filter) {
    return dynamic_cast<const GlassBackgroundFilter *>(&filter) ||
           dynamic_cast<const GlassForegroundFilter *>(&filter) ||
           dynamic_cast<const DisplacementMapFilter *>(&filter);
}

bool isBlurFilter(const Filter &filter) {
    return dynamic_cast<const BlurFilter *>(&filter) || dynamic_cast<const VariableBlurFilter *>(&filter);
}

} // namespace

PixelBounds rasterRoundRect(const Rect &rect) {
    if (std::max(rect.size.width, rect.size.height) >= kMaxRasterDimension) {
        return PixelBounds::infinite();
    }
    constexpr float bias = 0.5f;
    const int32_t x0 = (int32_t)std::floor(bias + (float)rect.origin.x);
    const int32_t x1 = (int32_t)std::floor(bias + (float)(rect.origin.x + rect.size.width));
    const int32_t y0 = (int32_t)std::floor(bias + (float)rect.origin.y);
    const int32_t y1 = (int32_t)std::floor(bias + (float)(rect.origin.y + rect.size.height));
    return {x0, y0, x1 - x0, y1 - y0};
}

Rect roundInwardsClamped(Rect rect) {
    const double width = rect.size.width;
    const double height = rect.size.height;
    if (!(std::max(width, height) < kMaxFiniteDimension) || !(std::min(width, height) > 0)) {
        return rect;
    }
    double x0 = std::ceil(rect.origin.x);
    double x1 = std::floor(rect.origin.x + width);
    if (width < 2) {
        x0 = std::floor(rect.origin.x);
        x1 = x0 + 1;
    }
    double y0 = std::ceil(rect.origin.y);
    double y1 = std::floor(rect.origin.y + height);
    if (height < 2) {
        y0 = std::floor(rect.origin.y);
        y1 = y0 + 1;
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

PixelBounds exteriorOf(const Rect &rect) {
    if (!(rect.size.width > 0) || !(rect.size.height > 0)) {
        return {};
    }
    const double x0 = std::floor(rect.origin.x);
    const double y0 = std::floor(rect.origin.y);
    const double x1 = std::ceil(rect.origin.x + rect.size.width);
    const double y1 = std::ceil(rect.origin.y + rect.size.height);
    return {(int32_t)x0, (int32_t)y0, (int32_t)(x1 - x0), (int32_t)(y1 - y0)};
}

std::optional<BackdropCaptureGeometry> backdropCaptureGeometry(
    const BackdropGroup &group,
    const BackdropState &capturing,
    const PixelBounds &clip,
    std::array<double, 2> axisScale,
    const std::vector<std::shared_ptr<Filter>> &filters,
    std::optional<ProjectionMatrix> bufferTransform,
    const Layer *capturingLayer
) {
    // Seed the group rectangle from the first drawn member and unite every other item's projected corners.
    const auto found = std::find_if(group.items.begin(), group.items.end(), [&](const auto &item) {
        return item.state == &capturing;
    });
    if (found == group.items.end()) {
        return std::nullopt;
    }
    BackdropCaptureGeometry geometry;
    geometry.capturingItem = (size_t)(found - group.items.begin());
    const auto &capturingItem = *found;
    geometry.bufferTransform = bufferTransform.value_or(capturingItem.transform);
    const auto inverse = inverseClipProjection(capturingItem.transform);
    if (!inverse) {
        return std::nullopt;
    }
    geometry.groupRect = capturingItem.rect;
    geometry.corners.reserve(group.items.size());
    for (size_t index = 0; index < group.items.size(); ++index) {
        const auto &item = group.items[index];
        const Rect &r = item.rect;
        const auto toCapturing = multiply(*inverse, item.transform);
        const std::array<std::array<double, 2>, 4> points = {{
            {r.origin.x, r.origin.y},
            {r.origin.x + r.size.width, r.origin.y},
            {r.origin.x + r.size.width, r.origin.y + r.size.height},
            {r.origin.x, r.origin.y + r.size.height},
        }};
        BackdropItemCorners corners;
        for (size_t corner = 0; corner < 4; ++corner) {
            const auto mapped = index == geometry.capturingItem
                                    ? points[corner]
                                    : applied(toCapturing, points[corner][0], points[corner][1]);
            corners[corner] = {(float)mapped[0], (float)mapped[1]};
        }
        geometry.corners.push_back(corners);
        if (index == geometry.capturingItem) {
            continue;
        }
        float minX = corners[0][0], maxX = corners[0][0], minY = corners[0][1], maxY = corners[0][1];
        for (const auto &corner : corners) {
            minX = std::min(minX, corner[0]);
            maxX = std::max(maxX, corner[0]);
            minY = std::min(minY, corner[1]);
            maxY = std::max(maxY, corner[1]);
        }
        const Rect box{(double)minX, (double)minY, (double)(maxX - minX), (double)(maxY - minY)};
        if (!(box.size.width > 0) || !(box.size.height > 0)) {
            continue;
        }
        const Rect &current = geometry.groupRect;
        if (!(current.size.width > 0) || !(current.size.height > 0)) {
            geometry.groupRect = box;
        } else {
            geometry.groupRect = united(current, box);
        }
    }
    geometry.scale = (float)std::fmax(std::fmin(group.scale(), 1.0f), 0.01);
    // Use the merged filters, or the member's filters for a single-member group. The first blur supplies edge bounds and the last displacement filter supplies the extent.
    const std::vector<std::shared_ptr<Filter>> *edgeFilters = nullptr;
    if (!group.mergedFilters.empty()) {
        edgeFilters = &group.mergedFilters;
    } else if (group.items.size() == 1 && !filters.empty()) {
        edgeFilters = &filters;
    }
    if (edgeFilters) {
        const Filter *displacement = nullptr;
        const Filter *blur = nullptr;
        for (const auto &filter : *edgeFilters) {
            if (!filter) {
                continue;
            }
            if (isDisplacementFilter(*filter)) {
                displacement = filter.get();
            } else if (!blur && isBlurFilter(*filter)) {
                blur = filter.get();
            }
        }
        if (displacement) {
            geometry.displacementExtent = displacementEdgeExtent(*displacement, axisScale);
        }
        if (const auto *gaussian = dynamic_cast<const BlurFilter *>(blur); gaussian && !group.mergedFilters.empty()) {
            geometry.edgesBounded = gaussianBlurBounds(*gaussian, capturingLayer).has_value();
            geometry.edgesNormalized = geometry.edgesBounded && gaussian->normalizesEdges();
        }
    }
    const bool roundsInwards = geometry.displacementExtent[0] != 0 || geometry.displacementExtent[1] != 0;
    if (group.maximumDisplacement > 0) {
        geometry.displacement = (float)(group.maximumDisplacement * axisScale[0]);
    }
    // Project the group rectangle into device pixels, clip, round, and scale to buffer texels.
    const auto device = projectedBounds({ProjectionBoundsKind::Finite, geometry.groupRect}, geometry.bufferTransform);
    if (device.kind != ProjectionBoundsKind::Finite) {
        return std::nullopt;
    }
    const auto clipped = hasArea(clip) ? intersectedRect(device.rect, clip) : std::nullopt;
    if (!clipped) {
        return std::nullopt;
    }
    geometry.deviceRect = *clipped;
    // Capture the exterior pixel bounds of the coverage surface to include antialiased texels at fractional edges.
    const bool vibrantCoverage = capturingLayer && vibrantCoverageFilter(*capturingLayer) != nullptr;
    const double scale = geometry.scale;
    Rect rounded;
    if (roundsInwards) {
        rounded = *clipped;
        if (scale != 1) {
            rounded = {rounded.origin.x * scale, rounded.origin.y * scale, rounded.size.width * scale,
                rounded.size.height * scale};
        }
        rounded = roundInwardsClamped(rounded);
    } else {
        const PixelBounds bounds = vibrantCoverage ? exteriorOf(*clipped) : rasterRoundRect(*clipped);
        rounded = {(double)bounds.x, (double)bounds.y, (double)bounds.width, (double)bounds.height};
        if (scale != 1) {
            rounded = {rounded.origin.x * scale, rounded.origin.y * scale, rounded.size.width * scale,
                rounded.size.height * scale};
        }
    }
    geometry.unscaledRect = roundsInwards ? *clipped : [&] {
        const PixelBounds bounds = vibrantCoverage ? exteriorOf(*clipped) : rasterRoundRect(*clipped);
        return Rect{(double)bounds.x, (double)bounds.y, (double)bounds.width, (double)bounds.height};
    }();
    geometry.bufferRect = exteriorOf(rounded);
    if (!hasArea(geometry.bufferRect)) {
        return std::nullopt;
    }
    // Bounded, normalized edges outset the buffer rectangle by one texel to leave a cleared border ring.
    if (geometry.outset()) {
        const auto &rect = geometry.bufferRect;
        geometry.bufferRect = {rect.x - 1, rect.y - 1, rect.width + 2, rect.height + 2};
    }
    // The surface's extension past the rect.
    geometry.padding = geometry.displacement > 0
                           ? std::max(15, (int32_t)std::ceil(geometry.scale * geometry.displacement)) + 1
                           : 16;
    return geometry;
}

void appendBackdropCopyQuads(
    const PixelBounds &rect,
    const PixelBounds &source,
    float scale,
    const Rect &unscaledRect,
    std::vector<BackdropCopyQuad> &quads
) {
    const int32_t rx0 = std::max(rect.x, source.x);
    const int32_t ry0 = std::max(rect.y, source.y);
    const int32_t rx1 = std::min(rect.x + rect.width, source.x + source.width);
    const int32_t ry1 = std::min(rect.y + rect.height, source.y + source.height);
    if (rx1 <= rx0 || ry1 <= ry0) {
        return;
    }
    const float s = scale;
    const float k = 1.0f / s;
    const float X0 = std::floor(s * (float)rx0);
    const float Y0 = std::floor(s * (float)ry0);
    const float X1 = std::ceil(s * (float)rx1);
    const float Y1 = std::ceil(s * (float)ry1);
    const float u0 = (X0 - s * (float)rx0) * k + (float)(rx0 - source.x);
    const float v0 = (Y0 - s * (float)ry0) * k + (float)(ry0 - source.y);
    const float u1 = (X1 - s * (float)rx1) * k + (float)(rx1 - source.x);
    const float v1 = (Y1 - s * (float)ry1) * k + (float)(ry1 - source.y);
    const auto quad = [&](float x0, float y0, float x1, float y1, std::array<float, 2> t00, std::array<float, 2> t10,
                          std::array<float, 2> t11, std::array<float, 2> t01) {
        quads.push_back({x0, y0, x1, y1, {t00, t10, t11, t01}});
    };
    quad(X0, Y0, X1, Y1, {u0, v0}, {u1, v0}, {u1, v1}, {u0, v1});
    if (scale == 1.0f) {
        return;
    }
    const bool left = unscaledRect.origin.x == (double)rx0;
    const bool top = unscaledRect.origin.y == (double)ry0;
    const bool right = unscaledRect.origin.x + unscaledRect.size.width == (double)rx1;
    const bool bottom = unscaledRect.origin.y + unscaledRect.size.height == (double)ry1;
    const float ul = u0 + 0.5f;
    const float ur = u1 - 0.5f;
    const float vt = v0 + 0.5f;
    const float vb = v1 - 0.5f;
    if (left) {
        quad(X0 - 1, Y0, X0, Y1, {ul, v0}, {ul, v0}, {ul, v1}, {ul, v1});
        if (top) {
            quad(X0 - 1, Y0 - 1, X0, Y0, {ul, vt}, {ul, vt}, {ul, vt}, {ul, vt});
        }
    }
    if (top) {
        quad(X0, Y0 - 1, X1, Y0, {u0, vt}, {u1, vt}, {u1, vt}, {u0, vt});
        if (right) {
            quad(X1, Y0 - 1, X1 + 1, Y0, {ur, vt}, {ur, vt}, {ur, vt}, {ur, vt});
        }
    }
    if (right) {
        quad(X1, Y0, X1 + 1, Y1, {ur, v0}, {ur, v0}, {ur, v1}, {ur, v1});
        if (bottom) {
            quad(X1, Y1, X1 + 1, Y1 + 1, {ur, vb}, {ur, vb}, {ur, vb}, {ur, vb});
        }
    }
    if (bottom) {
        quad(X0, Y1, X1, Y1 + 1, {u0, vb}, {u1, vb}, {u1, vb}, {u0, vb});
        if (left) {
            quad(X0 - 1, Y1, X0, Y1 + 1, {ul, vb}, {ul, vb}, {ul, vb}, {ul, vb});
        }
    }
}

void appendBackdropEdgeStrips(
    const PixelBounds &rect,
    const std::vector<PixelBounds> &valid,
    const PixelBounds &source,
    float scale,
    std::vector<BackdropCopyQuad> &quads
) {
    // The width in double, as `(int)(16.0 / scale + 1.0)`; the extent argument is zero here.
    const auto width = (int32_t)(16.0 / (double)scale + 1.0);
    const PixelBounds strips[8] = {
        {rect.x, rect.y - width, rect.width, width},
        {rect.x - width, rect.y, width, rect.height},
        {rect.x, rect.height + rect.y, rect.width, width},
        {rect.width + rect.x, rect.y, width, rect.height},
        {rect.x - width, rect.y - width, width, width},
        {rect.x - width, rect.height + rect.y, width, width},
        {rect.width + rect.x, rect.height + rect.y, width, width},
        {rect.width + rect.x, rect.y - width, width, width},
    };
    const auto cx = (float)((double)(rect.x - source.x) + 0.5);
    const auto cy = (float)((double)(rect.y - source.y) + 0.5);
    const float fx = cx + (float)rect.width;
    const float fy = cy + (float)rect.height;
    const float coordinates[8][4] = {
        {cx - 0.5f, cy, fx - 0.5f, cy},
        {cx, cy - 0.5f, cx, fy - 0.5f},
        {cx - 0.5f, fy - 1.0f, fx - 0.5f, fy - 1.0f},
        {fx - 1.0f, cy - 0.5f, fx - 1.0f, fy - 0.5f},
        {cx, cy, cx, cy},
        {cx, fy - 1.0f, cx, fy - 1.0f},
        {fx - 1.0f, fy - 1.0f, fx - 1.0f, fy - 1.0f},
        {fx - 1.0f, cy, fx - 1.0f, cy},
    };
    for (int strip = 0; strip != 8; ++strip) {
        // The strip less the valid shape, as rectangles.
        std::vector<PixelBounds> pieces = {strips[strip]};
        for (const auto &cut : valid) {
            std::vector<PixelBounds> next;
            for (const auto &piece : pieces) {
                const int32_t x0 = std::max(piece.x, cut.x);
                const int32_t y0 = std::max(piece.y, cut.y);
                const int32_t x1 = std::min(piece.x + piece.width, cut.x + cut.width);
                const int32_t y1 = std::min(piece.y + piece.height, cut.y + cut.height);
                if (x1 <= x0 || y1 <= y0) {
                    next.push_back(piece);
                    continue;
                }
                const int32_t px1 = piece.x + piece.width;
                const int32_t py1 = piece.y + piece.height;
                if (y0 > piece.y) {
                    next.push_back({piece.x, piece.y, piece.width, y0 - piece.y});
                }
                if (py1 > y1) {
                    next.push_back({piece.x, y1, piece.width, py1 - y1});
                }
                if (x0 > piece.x) {
                    next.push_back({piece.x, y0, x0 - piece.x, y1 - y0});
                }
                if (px1 > x1) {
                    next.push_back({x1, y0, px1 - x1, y1 - y0});
                }
            }
            pieces = std::move(next);
        }
        const float *c = coordinates[strip];
        for (const auto &piece : pieces) {
            if (piece.width <= 0 || piece.height <= 0) {
                continue;
            }
            quads.push_back({scale * (float)piece.x, scale * (float)piece.y, scale * (float)(piece.width + piece.x),
                scale * (float)(piece.height + piece.y), {{{c[0], c[1]}, {c[2], c[1]}, {c[2], c[3]}, {c[0], c[3]}}}});
        }
    }
}

bool replicatesBackdropEdges(float displacement, const PixelBounds &source, const Rect &unscaledRect) {
    if (!(displacement > 0)) {
        return false;
    }
    // The capture rect's exterior as a shape, intersected with the source's bounds; the bounds of a
    // shape without area are empty.
    const PixelBounds exterior = exteriorOf(unscaledRect);
    const int32_t x0 = std::max(exterior.x, source.x);
    const int32_t y0 = std::max(exterior.y, source.y);
    const int32_t x1 = std::min(exterior.x + exterior.width, source.x + source.width);
    const int32_t y1 = std::min(exterior.y + exterior.height, source.y + source.height);
    const PixelBounds covered = x1 > x0 && y1 > y0 ? PixelBounds{x0, y0, x1 - x0, y1 - y0} : PixelBounds{};
    // Differing bounds, and no earlier source's bounds to contain them.
    return !(covered == exterior);
}

BackdropComputeExclusions backdropComputeExclusions(
    const BackdropCaptureGeometry &geometry, const PixelBounds &source, bool imageBlocks
) {
    BackdropComputeExclusions exclusions;
    exclusions.glassEdgeReplication =
        replicatesBackdropEdges(geometry.displacement, source, geometry.unscaledRect);
    exclusions.boundedEdgeReplication = geometry.edgesBounded && !geometry.edgesNormalized;
    exclusions.noImageBlocks = !imageBlocks;
    return exclusions;
}

BackdropDownsampleMode backdropDownsampleMode(float scale) {
    if (scale >= 0.5f) {
        return BackdropDownsampleMode::None;
    }
    return scale >= 0.25f ? BackdropDownsampleMode::FourTaps : BackdropDownsampleMode::SixteenTaps;
}

int32_t backdropSamplingOutset(float scale) {
    if (scale == 1) {
        return 0;
    }
    const int32_t taps = scale >= 0.5f ? 1 : (scale >= 0.25f ? 2 : 4);
    return static_cast<int32_t>(std::ceil(0.5f / scale)) + taps;
}

BackdropDownsampleTaps backdropDownsampleTaps(BackdropDownsampleMode mode, float scale) {
    BackdropDownsampleTaps taps;
    if (mode == BackdropDownsampleMode::FourTaps) {
        // Place 2x2 bilinear taps at quarter-footprint centers across the downsampled texel.
        const float d = std::clamp(0.25f / scale, 0.5f, 1.0f);
        taps.offsets = {{{-d, d}, {d, d}, {-d, -d}, {d, -d}}};
        taps.weights = {0.25f, 0.25f, 0.25f, 0.25f};
    } else if (mode == BackdropDownsampleMode::SixteenTaps) {
        // Place 4x4 bilinear taps uniformly at ±e and ±3e across the downsampled texel footprint.
        const float e = std::clamp(0.125f / scale, 0.5f, 1.0f);
        const float e3 = e * 3.0f;
        taps.offsets = {{{e, e}, {e, e3}, {e3, e}, {e3, e3}}};
    }
    return taps;
}

void appendBackdropComputeQuads(
    const PixelBounds &rect,
    const PixelBounds &source,
    std::array<uint32_t, 2> sourceTextureSize,
    float scale,
    const Rect &unscaledRect,
    std::array<int32_t, 2> destinationOrigin,
    std::array<uint32_t, 2> destinationSize,
    std::vector<BackdropComputeQuad> &quads
) {
    // Intersect the capture rectangle with the available source bounds.
    const int32_t rx0 = std::max(rect.x, source.x);
    const int32_t ry0 = std::max(rect.y, source.y);
    const int32_t rw = std::min(rect.x + rect.width, source.x + source.width) - rx0;
    const int32_t rh = std::min(rect.y + rect.height, source.y + source.height) - ry0;
    if (rw <= 0 || rh <= 0 || sourceTextureSize[0] == 0 || sourceTextureSize[1] == 0 ||
        destinationSize[0] == 0 || destinationSize[1] == 0) {
        return;
    }
    const float s = scale;
    const float k = 1.0f / s;
    // Positions in float, including the 1-texel border ring where a scaled edge meets the capture rect.
    const float sx0 = (float)rx0 * s;
    const float sy0 = (float)ry0 * s;
    const float sx1 = (float)(rx0 + rw) * s;
    const float sy1 = (float)(ry0 + rh) * s;
    float X0 = std::floor(sx0);
    float Y0 = std::floor(sy0);
    float X1 = std::ceil(sx1);
    float Y1 = std::ceil(sy1);
    if (s != 1.0f) {
        if (unscaledRect.origin.x == (double)rx0) {
            X0 -= 1.0f;
        }
        if (unscaledRect.origin.y == (double)ry0) {
            Y0 -= 1.0f;
        }
        if (unscaledRect.size.width + unscaledRect.origin.x == (double)(rw + rx0)) {
            X1 += 1.0f;
        }
        if (unscaledRect.size.height + unscaledRect.origin.y == (double)(rh + ry0)) {
            Y1 += 1.0f;
        }
    }
    // The destination's projection: its texels relative to the buffer rect's origin to normalized device
    // coordinates, y up.
    const float width = (float)destinationSize[0];
    const float height = (float)destinationSize[1];
    const float px = 2.0f / width;
    const float py = -2.0f / height;
    const float tx = -1.0f - px * (float)destinationOrigin[0];
    const float ty = 1.0f - py * (float)destinationOrigin[1];
    const float scaledX0 = px * X0;
    const float scaledY0 = py * Y0;
    const float scaledX1 = px * X1;
    const float scaledY1 = py * Y1;
    const float ndcX0 = scaledX0 + tx;
    const float ndcY0 = scaledY0 + ty;
    const float ndcX1 = scaledX1 + tx;
    const float ndcY1 = scaledY1 + ty;
    // The written texels: each edge clamped to [0, size], then the texels whose centres it covers.
    const auto clamped = [](float value, float size) { return std::max(std::min(value, size), 0.0f); };
    const auto texel = [](float value) { return (uint32_t)std::max(std::ceil(value - 0.5f), 0.0f); };
    const uint32_t x0 = texel(clamped((0.5f + ndcX0 * 0.5f) * width, width));
    const uint32_t x1 = texel(clamped((0.5f + ndcX1 * 0.5f) * width, width));
    const uint32_t y0 = texel(clamped((0.5f - ndcY0 * 0.5f) * height, height));
    const uint32_t y1 = texel(clamped((0.5f - ndcY1 * 0.5f) * height, height));
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    // The texture coordinates at the quad's corners, through the source's texture matrix (one over its texture
    // size, no translation: no surface here is flipped).
    const float msx = 1.0f / (float)sourceTextureSize[0];
    const float msy = 1.0f / (float)sourceTextureSize[1];
    const float relX0 = (float)(rx0 - source.x);
    const float relY0 = (float)(ry0 - source.y);
    const float relX1 = (float)(rx0 - source.x + rw);
    const float relY1 = (float)(ry0 - source.y + rh);
    const float startU = (relX0 + (X0 - sx0) * k) * msx;
    const float startV = (relY0 + (Y0 - sy0) * k) * msy;
    const float endU = (relX1 + (X1 - sx1) * k) * msx;
    const float endV = (relY1 + (Y1 - sy1) * k) * msy;
    // Extend to the destination's normalized corners in double precision.
    const double spanX = (double)(scaledX1 - scaledX0);
    const double spanY = (double)(scaledY1 - scaledY0);
    const double rangeU = (double)(endU - startU);
    const double rangeV = (double)(endV - startV);
    const float cornerU0 = (float)((-1.0 - (double)ndcX0) * rangeU / spanX + (double)startU);
    const float cornerV0 = (float)((1.0 - (double)ndcY0) * rangeV / spanY + (double)startV);
    const float cornerU1 = (float)((1.0 - (double)ndcX0) * rangeU / spanX + (double)startU);
    const float cornerV1 = (float)((-1.0 - (double)ndcY0) * rangeV / spanY + (double)startV);
    const float sourceWidth = (float)sourceTextureSize[0];
    const float sourceHeight = (float)sourceTextureSize[1];
    BackdropComputeQuad quad;
    quad.delta = {(cornerU1 - cornerU0) * sourceWidth / width, (cornerV1 - cornerV0) * sourceHeight / height};
    quad.src = {
        (float)((double)(cornerU0 * sourceWidth) + 0.5 * (double)quad.delta[0]),
        (float)((double)(cornerV0 * sourceHeight) + 0.5 * (double)quad.delta[1]),
    };
    // The clamp: the written part of the quad within [0, the source's size], inset by half a source
    // pixel.
    const float lowU = std::max(std::max(startU, cornerU0), 0.0f) * sourceWidth;
    const float lowV = std::max(std::max(startV, cornerV0), 0.0f) * sourceHeight;
    const float highU = std::min(msx * (float)source.width, std::min(cornerU1, endU)) * sourceWidth;
    const float highV = std::min(msy * (float)source.height, std::min(cornerV1, endV)) * sourceHeight;
    quad.clamp = {
        std::fmax(std::min(highU, lowU), 0.0f) + 0.5f,
        std::fmax(std::min(highV, lowV), 0.0f) + 0.5f,
        std::min(std::max(lowU, highU), sourceWidth) - 0.5f,
        std::min(std::max(lowV, highV), sourceHeight) - 0.5f,
    };
    quad.region = {x0, y0, x1, y1};
    quad.inner = quad.region;
    quads.push_back(quad);
}

std::optional<BackdropComputeDispatch> backdropComputeDispatch(
    const std::vector<BackdropComputeQuad> &quads, bool clears, std::array<uint32_t, 2> destinationSize
) {
    if (quads.empty() && !clears) {
        return std::nullopt;
    }
    BackdropComputeDispatch dispatch;
    if (clears) {
        dispatch = {0, 0, (destinationSize[0] + 31) & ~31u, (destinationSize[1] + 31) & ~31u};
    } else {
        dispatch = {UINT32_MAX, UINT32_MAX, 0, 0};
    }
    for (const auto &quad : quads) {
        dispatch.x0 = std::min(dispatch.x0, quad.region[0] & ~31u);
        dispatch.y0 = std::min(dispatch.y0, quad.region[1] & ~31u);
        dispatch.x1 = std::max(dispatch.x1, (quad.region[2] + 31) & ~31u);
        dispatch.y1 = std::max(dispatch.y1, (quad.region[3] + 31) & ~31u);
    }
    return dispatch;
}

} // namespace ipr::rendering
