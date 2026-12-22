//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Path/Path.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ipr::rendering::shadow {

using Point = ipr::path::Vec2;
using Cubic = ipr::path::Cubic;

/// Clean-room analytical scanline rasterizer using adaptive De Casteljau curve flattening
/// and exact trapezoidal signed-area pixel coverage accumulation (non-zero winding rule).
class ScanConverter {
public:
    void addPath(const ipr::Path &path) {
        Point current{};
        Point start{};
        bool hasOpenSubpath = false;
        path.enumerateElements([&](ipr::path::Verb verb, const Point *points, size_t) {
            switch (verb) {
                case ipr::path::Verb::Move:
                    if (hasOpenSubpath) {
                        addSegment(current, start);
                    }
                    current = start = points[0];
                    hasOpenSubpath = true;
                    break;
                case ipr::path::Verb::Line:
                    addSegment(current, points[0]);
                    current = points[0];
                    break;
                case ipr::path::Verb::Quad: {
                    const Point c1 = current + (points[0] - current) * (2.0 / 3.0);
                    const Point c2 = points[1] + (points[0] - points[1]) * (2.0 / 3.0);
                    flattenCubic({{current, c1, c2, points[1]}}, 0);
                    current = points[1];
                    break;
                }
                case ipr::path::Verb::Cubic:
                    flattenCubic({{current, points[0], points[1], points[2]}}, 0);
                    current = points[2];
                    break;
                case ipr::path::Verb::Close:
                    if (hasOpenSubpath) {
                        addSegment(current, start);
                        current = start;
                        hasOpenSubpath = false;
                    }
                    break;
            }
            return true;
        });
        if (hasOpenSubpath) {
            addSegment(current, start);
        }
    }

    std::vector<uint8_t> renderMask(int width, int height, int originX = 0, int originY = 0) const {
        if (width <= 0 || height <= 0) {
            return {};
        }
        std::vector<uint8_t> mask(static_cast<size_t>(width) * static_cast<size_t>(height), 0);
        std::vector<float> areaRow(static_cast<size_t>(width), 0.0f);
        std::vector<float> carryRow(static_cast<size_t>(width + 1), 0.0f);

        for (int row = 0; row < height; ++row) {
            const float y0 = static_cast<float>(originY + row);
            const float y1 = y0 + 1.0f;
            std::fill(areaRow.begin(), areaRow.end(), 0.0f);
            std::fill(carryRow.begin(), carryRow.end(), 0.0f);
            float baseWinding = 0.0f;

            for (const Segment &seg : segments_) {
                if (seg.yMax <= y0 || seg.yMin >= y1) {
                    continue;
                }
                const float cy0 = std::max(seg.yMin, y0);
                const float cy1 = std::min(seg.yMax, y1);
                const float dy = cy1 - cy0;
                if (!(dy > 0.0f)) {
                    continue;
                }
                const float xA = seg.xAtY(cy0);
                const float xB = seg.xAtY(cy1);
                const float xLeft = std::min(xA, xB);
                const float xRight = std::max(xA, xB);
                const float signedDy = seg.winding * dy;

                const float relLeft = xLeft - static_cast<float>(originX);
                const float relRight = xRight - static_cast<float>(originX);
                if (relRight <= 0.0f) {
                    baseWinding += signedDy;
                    continue;
                }
                if (relLeft >= static_cast<float>(width)) {
                    continue;
                }

                const int colStart = std::max(0, static_cast<int>(std::floor(relLeft)));
                const int colEnd = std::min(width - 1, static_cast<int>(std::floor(relRight)));
                const float span = relRight - relLeft;
                if (span < 1e-6f) {
                    const float fracRight = static_cast<float>(colStart + 1) - relLeft;
                    areaRow[static_cast<size_t>(colStart)] += signedDy * std::clamp(fracRight, 0.0f, 1.0f);
                    carryRow[static_cast<size_t>(colStart + 1)] += signedDy;
                    continue;
                }

                const float invSpan = 1.0f / span;
                for (int col = colStart; col <= colEnd; ++col) {
                    const float px0 = std::max(relLeft, static_cast<float>(col));
                    const float px1 = std::min(relRight, static_cast<float>(col + 1));
                    const float segDx = px1 - px0;
                    const float subDy = signedDy * (segDx * invSpan);
                    const float midX = 0.5f * (px0 + px1);
                    const float rightFill = static_cast<float>(col + 1) - midX;
                    areaRow[static_cast<size_t>(col)] += subDy * rightFill;
                    carryRow[static_cast<size_t>(col + 1)] += subDy;
                }
                if (relLeft < 0.0f) {
                    baseWinding += signedDy * ((-relLeft) * invSpan);
                }
            }

            float runningWinding = baseWinding;
            uint8_t *dst = mask.data() + static_cast<size_t>(row) * static_cast<size_t>(width);
            for (int col = 0; col < width; ++col) {
                runningWinding += carryRow[static_cast<size_t>(col)];
                const float coverage = std::clamp(std::abs(runningWinding + areaRow[static_cast<size_t>(col)]), 0.0f, 1.0f);
                dst[col] = static_cast<uint8_t>(std::lround(coverage * 255.0f));
            }
        }
        return mask;
    }

private:
    struct Segment {
        float yMin;
        float yMax;
        float xAtYMin;
        float slope;
        float winding;

        float xAtY(float y) const {
            return xAtYMin + (y - yMin) * slope;
        }
    };

    static constexpr double kFlatnessTolerance = 0.125;
    static constexpr int kMaxSubdivisionDepth = 10;

    std::vector<Segment> segments_;

    void addSegment(Point a, Point b) {
        const double dy = b.y - a.y;
        if (std::abs(dy) < 1e-6) {
            return;
        }
        const bool downward = dy > 0.0;
        const Point top = downward ? a : b;
        const Point bottom = downward ? b : a;
        const float yMin = static_cast<float>(top.y);
        const float yMax = static_cast<float>(bottom.y);
        if (!(yMax > yMin)) {
            return;
        }
        const float slope = static_cast<float>((bottom.x - top.x) / (bottom.y - top.y));
        segments_.push_back({yMin, yMax, static_cast<float>(top.x), slope, downward ? 1.0f : -1.0f});
    }

    void flattenCubic(const Cubic &c, int depth) {
        const Point d1 = c.p[1] * 3.0 - c.p[0] * 2.0 - c.p[3];
        const Point d2 = c.p[2] * 3.0 - c.p[3] * 2.0 - c.p[0];
        const double maxDeviationSq = std::max(d1.lengthSquared(), d2.lengthSquared());
        // Bound cubic deviation from chord p0-p3: max distance <= (3 / 16) * max(|d1|, |d2|).
        constexpr double kThresholdSq = (16.0 * kFlatnessTolerance / 3.0) * (16.0 * kFlatnessTolerance / 3.0);
        if (depth >= kMaxSubdivisionDepth || maxDeviationSq <= kThresholdSq) {
            addSegment(c.p[0], c.p[3]);
            return;
        }
        Cubic left{};
        Cubic right{};
        c.split(0.5, left, right);
        flattenCubic(left, depth + 1);
        flattenCubic(right, depth + 1);
    }
};

} // namespace ipr::rendering::shadow
