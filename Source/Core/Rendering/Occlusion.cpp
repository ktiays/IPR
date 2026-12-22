//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/Occlusion.h"
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>

namespace ipr::rendering {

bool coversEntry(const Rect &cover, const Rect &entry) {
    const Rect c = standardized(cover);
    const Rect e = standardized(entry);
    if (!std::isfinite(c.origin.x) || !std::isfinite(c.origin.y) || !std::isfinite(c.size.width) ||
        !std::isfinite(c.size.height) || !std::isfinite(e.origin.x) || !std::isfinite(e.origin.y) ||
        !std::isfinite(e.size.width) || !std::isfinite(e.size.height)) {
        return false;
    }
    // Pixel-aligned rectangles cover whole pixels. Equal edges do not need an
    // antialiasing margin: covers are opaque, unclipped and have no edge coverage.
    const auto aligned = [](const Rect &rect) {
        const double right = rect.origin.x + rect.size.width;
        const double bottom = rect.origin.y + rect.size.height;
        return std::isfinite(right) && std::isfinite(bottom) && rect.origin.x == std::floor(rect.origin.x) &&
            rect.origin.y == std::floor(rect.origin.y) && right == std::floor(right) && bottom == std::floor(bottom);
    };
    if (aligned(c) && aligned(e)) {
        return c.origin.x <= e.origin.x && c.origin.y <= e.origin.y &&
            e.origin.x + e.size.width <= c.origin.x + c.size.width &&
            e.origin.y + e.size.height <= c.origin.y + c.size.height;
    }
    return c.origin.x + 1 <= e.origin.x && c.origin.y + 1 <= e.origin.y &&
        e.origin.x + e.size.width <= c.origin.x + c.size.width - 1 &&
        e.origin.y + e.size.height <= c.origin.y + c.size.height - 1;
}

std::vector<bool> occludedEntries(std::span<const OcclusionEntry> entries, size_t maxCovers) {
    std::vector<bool> occluded(entries.size(), false);
    // The covers after the current entry and before the next barrier, most recent first.
    std::deque<Rect> covers;
    for (size_t index = entries.size(); index-- > 0;) {
        const auto &entry = entries[index];
        if (entry.barrier) {
            covers.clear();
            continue;
        }
        for (const auto &cover : covers) {
            if (coversEntry(cover, entry.frame)) {
                occluded[index] = true;
                break;
            }
        }
        if (entry.covers && !occluded[index]) {
            covers.push_front(entry.frame);
            if (covers.size() > maxCovers) {
                covers.pop_back();
            }
        }
    }
    return occluded;
}

static std::atomic<bool> &occlusionCullingState() {
    static std::atomic<bool> state{[] {
        const char *value = std::getenv("IPR_OCCLUSION_CULL");
        return !(value && std::strcmp(value, "0") == 0);
    }()};
    return state;
}

bool occlusionCullingEnabled() {
    return occlusionCullingState().load(std::memory_order_relaxed);
}

void setOcclusionCullingEnabled(bool enabled) {
    occlusionCullingState().store(enabled, std::memory_order_relaxed);
}

} // namespace ipr::rendering
