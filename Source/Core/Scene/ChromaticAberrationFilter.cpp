//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/ChromaticAberrationFilter.h"
#include <algorithm>
#include <cmath>

namespace ipr {

namespace {

bool isFinite(Point value) {
    return std::isfinite(value.x) && std::isfinite(value.y);
}

bool isUnplaced(const Rect &rect) {
    return std::isinf(rect.origin.x) || std::isinf(rect.origin.y);
}

} // namespace

bool ChromaticAberrationFilter::isIdentity() const {
    return redOffset_.x == 0 && redOffset_.y == 0 && greenOffset_.x == 0 && greenOffset_.y == 0 && blueOffset_.x == 0 &&
           blueOffset_.y == 0;
}

std::array<float, 4> ChromaticAberrationFilter::offsetRange() const {
    const float red[2] = {static_cast<float>(redOffset_.x), static_cast<float>(redOffset_.y)};
    const float green[2] = {static_cast<float>(greenOffset_.x), static_cast<float>(greenOffset_.y)};
    const float blue[2] = {static_cast<float>(blueOffset_.x), static_cast<float>(blueOffset_.y)};
    std::array<float, 4> range{};
    for (size_t axis = 0; axis < 2; ++axis) {
        range[axis] = std::fmin(red[axis], std::fmin(green[axis], std::fmin(blue[axis], 0.0f)));
        range[2 + axis] = std::fmax(red[axis], std::fmax(green[axis], std::fmax(blue[axis], 0.0f)));
    }
    return range;
}

double ChromaticAberrationFilter::inputMargin() const {
    const auto range = offsetRange();
    return std::max({std::fabs((double)range[0]), std::fabs((double)range[1]), (double)range[2], (double)range[3]});
}

Rect ChromaticAberrationFilter::outputBounds(Rect bounds) const {
    if (isUnplaced(bounds)) {
        return bounds;
    }
    const auto range = offsetRange();
    bounds.origin.x += static_cast<double>(range[0]);
    bounds.origin.y += static_cast<double>(range[1]);
    bounds.size.width += static_cast<double>(range[2] + std::fabs(range[0]));
    bounds.size.height += static_cast<double>(range[3] + std::fabs(range[1]));
    return bounds;
}

double ChromaticAberrationFilter::regionOfInterestOutset() const {
    return inputMargin() + 1;
}

Rect ChromaticAberrationFilter::regionOfInterest(Rect request) const {
    if (isUnplaced(request)) {
        return request;
    }
    const auto range = offsetRange();
    request.origin.x -= static_cast<double>(range[2]);
    request.origin.y -= static_cast<double>(range[3]);
    request.size.width += static_cast<double>(range[2] + std::fabs(range[0]));
    request.size.height += static_cast<double>(range[3] + std::fabs(range[1]));
    if (request.size.width > 0 && request.size.height > 0 && std::isfinite(request.size.width) &&
        std::isfinite(request.size.height)) {
        request.origin.x -= 1;
        request.origin.y -= 1;
        request.size.width += 2;
        request.size.height += 2;
    }
    return request;
}

bool ChromaticAberrationFilter::setRedOffset(Point value) {
    return isFinite(value) && assign(redOffset_, value);
}

bool ChromaticAberrationFilter::setGreenOffset(Point value) {
    return isFinite(value) && assign(greenOffset_, value);
}

bool ChromaticAberrationFilter::setBlueOffset(Point value) {
    return isFinite(value) && assign(blueOffset_, value);
}

bool ChromaticAberrationFilter::setExtendsEdges(bool value) {
    return assign(extendsEdges_, value);
}

} // namespace ipr
