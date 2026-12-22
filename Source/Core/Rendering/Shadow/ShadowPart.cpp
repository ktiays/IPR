//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/Shadow/ShadowPart.h"
#include <algorithm>

namespace ipr::rendering {
namespace {

std::vector<double> shadowCoordinates(
    double start,
    double length,
    double scale,
    const std::vector<ShadowInterval> &intervals,
    double offset,
    bool punchout
) {
    double end = start + length / scale;
    std::vector<double> coordinates{start + offset};
    for (const auto &interval : intervals) {
        coordinates.push_back(interval.start + offset);
        coordinates.push_back(interval.end + offset);
        end += interval.end - interval.start;
    }
    coordinates.push_back(end + offset);
    if (punchout) {
        for (const auto &interval : intervals) {
            if (interval.start > start + offset && interval.start < end + offset) {
                coordinates.push_back(interval.start);
            }
            if (interval.end > start + offset && interval.end < end + offset) {
                coordinates.push_back(interval.end);
            }
        }
    }
    std::sort(coordinates.begin(), coordinates.end());
    coordinates.erase(std::unique(coordinates.begin(), coordinates.end()), coordinates.end());
    return coordinates;
}

Rect coordinateRect(Point first, Point last, Size size) {
    return {
        first.x / size.width,
        first.y / size.height,
        (last.x - first.x) / size.width,
        (last.y - first.y) / size.height
    };
}

} // namespace

std::optional<Rect> rectangularShadowPath(const Path &path, float radius) {
    const auto &data = path.data();
    if (data.points.size() != 4 ||
        data.verbs !=
            std::vector<path::Verb>{
                path::Verb::Move, path::Verb::Line, path::Verb::Line, path::Verb::Line, path::Verb::Close
            }) {
        return std::nullopt;
    }
    const auto &p = data.points;
    const bool horizontal = p[0].y == p[1].y && p[1].x == p[2].x && p[2].y == p[3].y && p[3].x == p[0].x;
    const bool vertical = p[0].x == p[1].x && p[1].y == p[2].y && p[2].x == p[3].x && p[3].y == p[0].y;
    const double width = std::abs(p[2].x - p[0].x);
    const double height = std::abs(p[2].y - p[0].y);
    if (!(horizontal || vertical) || width < radius * 5.6 || height < radius * 5.6) {
        return std::nullopt;
    }
    return Rect{std::min(p[0].x, p[2].x), std::min(p[0].y, p[2].y), width, height};
}

std::vector<ShadowPart> shadowPathParts(const PathShadowRaster &raster, Point offset) {
    const auto x = shadowCoordinates(
        raster.originX / raster.scale,
        raster.width,
        raster.scale,
        raster.horizontalIntervals,
        offset.x,
        raster.punchout
    );
    const auto y = shadowCoordinates(
        raster.originY / raster.scale,
        raster.height,
        raster.scale,
        raster.verticalIntervals,
        offset.y,
        raster.punchout
    );
    const Size size{double(raster.width), double(raster.height)};
    std::vector<ShadowPart> result;
    for (size_t row = 1; row < y.size(); ++row) {
        for (size_t column = 1; column < x.size(); ++column) {
            const Point first{x[column - 1], y[row - 1]};
            const Point last{x[column], y[row]};
            ShadowPart part;
            part.frame = {first.x, first.y, last.x - first.x, last.y - first.y};
            part.textureRect = coordinateRect(
                raster.pixelCoordinate({first.x - offset.x, first.y - offset.y}),
                raster.pixelCoordinate({last.x - offset.x, last.y - offset.y}),
                size
            );
            part.sourceRect =
                coordinateRect(raster.pixelCoordinate(first), raster.pixelCoordinate(last), size);
            result.push_back(part);
        }
    }
    return result;
}

void appendShadowSurround(std::vector<ShadowPart> &parts, Rect quad, Rect clip) {
    const double left = std::clamp(quad.origin.x, clip.origin.x, clip.origin.x + clip.size.width);
    const double right =
        std::clamp(quad.origin.x + quad.size.width, clip.origin.x, clip.origin.x + clip.size.width);
    const double top = std::clamp(quad.origin.y, clip.origin.y, clip.origin.y + clip.size.height);
    const double bottom =
        std::clamp(quad.origin.y + quad.size.height, clip.origin.y, clip.origin.y + clip.size.height);
    const auto append = [&](Rect frame) {
        if (frame.size.width > 0 && frame.size.height > 0) {
            parts.push_back({frame, {}, {}, true});
        }
    };
    append({clip.origin.x, clip.origin.y, clip.size.width, top - clip.origin.y});
    append({clip.origin.x, bottom, clip.size.width, clip.origin.y + clip.size.height - bottom});
    append({clip.origin.x, top, left - clip.origin.x, bottom - top});
    append({right, top, clip.origin.x + clip.size.width - right, bottom - top});
}

} // namespace ipr::rendering
