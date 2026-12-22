//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//
#pragma once
#include "Path/Path.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace ipr::rendering::shadow {
class Compression {
    public:
    struct Interval {
        double low;
        double high;
    };

    const std::vector<Interval> &intervals(int axis) const {
        return removed_[axis];
    }

    private:
    std::vector<Interval> removed_[2];

    public:
    static std::vector<Interval> merge(std::vector<Interval> values) {
        std::sort(values.begin(), values.end(), [](auto a, auto b) { return a.low < b.low; });
        std::vector<Interval> result;
        for (auto value : values) {
            if (!result.empty() && value.low <= result.back().high) {
                result.back().high = std::max(result.back().high, value.high);
            } else {
                result.push_back(value);
            }
        }
        return result;
    }

    Compression(const ipr::Path &path, double protection) {
        std::vector<Interval> eligible[2], protectedIntervals[2];
        auto addRect = [&](double minX, double minY, double maxX, double maxY) {
            const double low[2] = {minX, minY}, high[2] = {maxX, maxY};
            const bool flatX = maxX - minX < .000001;
            const bool flatY = maxY - minY < .000001;
            if (flatX && flatY) {
                return;
            }
            if (flatX || flatY) {
                const int axis = flatX ? 1 : 0;
                eligible[axis].push_back({low[axis], high[axis]});
                protectedIntervals[axis].push_back({low[axis] - protection, low[axis] + protection});
                protectedIntervals[axis].push_back({high[axis] - protection, high[axis] + protection});
            } else {
                for (int axis = 0; axis != 2; ++axis) {
                    protectedIntervals[axis].push_back({low[axis] - protection, high[axis] + protection});
                }
            }
        };
        ipr::path::Vec2 current{}, start{};
        int closes = 0;
        bool hasSegments = false;
        auto line = [&](auto end) {
            addRect(
                std::min(current.x, end.x),
                std::min(current.y, end.y),
                std::max(current.x, end.x),
                std::max(current.y, end.y)
            );
            current = end;
        };
        auto close = [&] {
            if (current.x != start.x || current.y != start.y) {
                line(start);
                ++closes;
            } else if (hasSegments) {
                ++closes;
            }
            hasSegments = false;
        };
        path.enumerateElements([&](ipr::path::Verb verb, const ipr::path::Vec2 *points, size_t count) {
            if (verb == ipr::path::Verb::Move) {
                current = start = points[0];
            } else if (verb == ipr::path::Verb::Close) {
                close();
            } else if (verb == ipr::path::Verb::Line) {
                line(points[0]);
                hasSegments = true;
            } else {
                auto low = current, high = current;
                for (size_t index = 0; index < count; ++index) {
                    low.x = std::min(low.x, points[index].x);
                    low.y = std::min(low.y, points[index].y);
                    high.x = std::max(high.x, points[index].x);
                    high.y = std::max(high.y, points[index].y);
                }
                addRect(low.x, low.y, high.x, high.y);
                current = points[count - 1];
                hasSegments = true;
            }
            return true;
        });
        close();
        if (closes > 1) {
            return;
        }
        for (int axis = 0; axis != 2; ++axis) {
            const auto protectedUnion = merge(protectedIntervals[axis]);
            for (auto value : merge(eligible[axis])) {
                auto append = [&](double low, double high) {
                    low = std::ceil(low);
                    high = std::floor(high);
                    if (high > low) {
                        removed_[axis].push_back({low, high});
                    }
                };
                for (auto barrier : protectedUnion) {
                    if (barrier.high <= value.low || barrier.low >= value.high) {
                        continue;
                    }
                    append(value.low, barrier.low);
                    value.low = std::max(value.low, barrier.high);
                    if (value.low >= value.high) {
                        break;
                    }
                }
                append(value.low, value.high);
            }
        }
    }

    double map(double value, int axis) const {
        double result = value;
        for (auto interval : removed_[axis]) {
            result -= std::clamp(value - interval.low, 0.0, interval.high - interval.low);
        }
        return result;
    }

    ipr::Path mapPath(const ipr::Path &path) const {
        ipr::Path result;
        path.enumerateElements([&](ipr::path::Verb verb, const ipr::path::Vec2 *points, size_t count) {
            ipr::path::Vec2 p[3];
            for (size_t index = 0; index < count; ++index) {
                p[index] = {map(points[index].x, 0), map(points[index].y, 1)};
            }
            switch (verb) {
                case ipr::path::Verb::Move:
                    result.moveToPoint(p[0]);
                    break;
                case ipr::path::Verb::Line:
                    result.addLineToPoint(p[0]);
                    break;
                case ipr::path::Verb::Quad:
                    result.addQuadCurveToPoint(p[1], p[0]);
                    break;
                case ipr::path::Verb::Cubic:
                    result.addCurveToPoint(p[2], p[0], p[1]);
                    break;
                case ipr::path::Verb::Close:
                    result.closeSubpath();
                    break;
            }
            return true;
        });
        return result;
    }
};
} // namespace ipr::rendering::shadow
