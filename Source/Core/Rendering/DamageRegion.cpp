//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/DamageRegion.h"
#include <algorithm>

namespace ipr::rendering {

PixelBounds unitedPixelBounds(PixelBounds a, PixelBounds b) {
    if (isEmptyPixelBounds(a)) {
        return isEmptyPixelBounds(b) ? PixelBounds{} : b;
    }
    if (isEmptyPixelBounds(b)) {
        return a;
    }
    const int64_t minX = std::min<int64_t>(a.x, b.x);
    const int64_t minY = std::min<int64_t>(a.y, b.y);
    const int64_t maxX = std::max<int64_t>(int64_t(a.x) + a.width, int64_t(b.x) + b.width);
    const int64_t maxY = std::max<int64_t>(int64_t(a.y) + a.height, int64_t(b.y) + b.height);
    return {int32_t(minX), int32_t(minY), int32_t(maxX - minX), int32_t(maxY - minY)};
}

PixelBounds intersectedPixelBounds(PixelBounds a, PixelBounds b) {
    const int64_t minX = std::max<int64_t>(a.x, b.x);
    const int64_t minY = std::max<int64_t>(a.y, b.y);
    const int64_t maxX = std::min<int64_t>(int64_t(a.x) + a.width, int64_t(b.x) + b.width);
    const int64_t maxY = std::min<int64_t>(int64_t(a.y) + a.height, int64_t(b.y) + b.height);
    if (maxX <= minX || maxY <= minY) {
        return {};
    }
    return {int32_t(minX), int32_t(minY), int32_t(maxX - minX), int32_t(maxY - minY)};
}

bool containsPixelBounds(PixelBounds outer, PixelBounds inner) {
    if (isEmptyPixelBounds(inner)) {
        return true;
    }
    if (isEmptyPixelBounds(outer)) {
        return false;
    }
    return inner.x >= outer.x && inner.y >= outer.y &&
        int64_t(inner.x) + inner.width <= int64_t(outer.x) + outer.width &&
        int64_t(inner.y) + inner.height <= int64_t(outer.y) + outer.height;
}

void DamageRegion::add(PixelBounds rect) {
    if (isEmptyPixelBounds(rect)) {
        return;
    }
    if (collapsed_) {
        rects_.front() = unitedPixelBounds(rects_.front(), rect);
        return;
    }
    for (const auto &held : rects_) {
        if (containsPixelBounds(held, rect)) {
            return;
        }
    }
    rects_.erase(
        std::remove_if(rects_.begin(), rects_.end(), [&](const PixelBounds &held) { return containsPixelBounds(rect, held); }),
        rects_.end()
    );
    rects_.push_back(rect);
    if (rects_.size() > kMaxRects) {
        const PixelBounds box = boundingBox();
        rects_.assign(1, box);
        collapsed_ = true;
    }
}

void DamageRegion::add(const DamageRegion &other) {
    for (const auto &rect : other.rects_) {
        add(rect);
    }
}

void DamageRegion::intersect(PixelBounds bounds) {
    for (auto &rect : rects_) {
        rect = intersectedPixelBounds(rect, bounds);
    }
    rects_.erase(std::remove_if(rects_.begin(), rects_.end(), isEmptyPixelBounds), rects_.end());
}

void DamageRegion::clear() {
    rects_.clear();
    collapsed_ = false;
}

PixelBounds DamageRegion::boundingBox() const {
    PixelBounds box;
    for (const auto &rect : rects_) {
        box = unitedPixelBounds(box, rect);
    }
    return box;
}

uint64_t DamageRegion::rectArea() const {
    uint64_t area = 0;
    for (const auto &rect : rects_) {
        area += uint64_t(rect.width) * uint64_t(rect.height);
    }
    return area;
}

bool DamageRegion::intersects(PixelBounds rect) const {
    for (const auto &held : rects_) {
        if (!isEmptyPixelBounds(intersectedPixelBounds(held, rect))) {
            return true;
        }
    }
    return false;
}

} // namespace ipr::rendering
