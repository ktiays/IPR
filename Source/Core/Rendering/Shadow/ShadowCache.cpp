//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/Shadow/ShadowCache.h"
#include "Rendering/Shadow/ShadowGeometry.h"
#include <algorithm>

namespace ipr::rendering {

std::shared_ptr<const Path>
ShadowCache::lookupRoundedRectPath(Rect bounds, CornerRadii radii, CornerCurve curve, double time) {
    const auto found = std::find_if(roundedPaths_.begin(), roundedPaths_.end(), [&](const auto &entry) {
        return entry.bounds == bounds && entry.radii == radii && entry.curve == curve;
    });
    if (found != roundedPaths_.end()) {
        found->lastUse = time;
        auto path = found->path;
        roundedPaths_.splice(roundedPaths_.begin(), roundedPaths_, found);
        return path;
    }
    auto path = std::make_shared<const Path>(shadowBoundsPath(bounds, radii, curve));
    roundedPaths_.push_front({bounds, radii, curve, time, path});
    return path;
}

std::shared_ptr<const Path> ShadowCache::pathForLayer(const std::shared_ptr<Layer> &layer) {
    if (!layer->shadowPath()) {
        explicitPaths_.erase(layer);
        return {};
    }
    auto &path = explicitPaths_[layer];
    if (!path || path->data() != *layer->shadowPath()) {
        path = std::make_shared<const Path>(*layer->shadowPath());
    }
    return path;
}

std::shared_ptr<const PathShadowRaster> ShadowCache::rasterForPath(
    const std::shared_ptr<const Path> &path, float radius, float contentsScale, bool punchout
) {
    if (!path) {
        return {};
    }
    auto &entries = rasters_[path];
    auto found = std::find_if(entries.begin(), entries.end(), [&](const auto &entry) {
        return entry.radius == radius && entry.contentsScale == contentsScale;
    });
    if (found != entries.end() && found->raster && (!punchout || found->punchout)) {
        return found->raster;
    }
    auto raster = rasterizeShadowPath(*path, radius, contentsScale, punchout);
    std::shared_ptr<const PathShadowRaster> result;
    if (raster) {
        result = std::make_shared<const PathShadowRaster>(std::move(*raster));
    }
    if (found != entries.end()) {
        found->punchout = punchout;
        found->raster = result;
    } else {
        entries.push_back({radius, contentsScale, punchout, result});
        if (entries.size() > 8) {
            entries.pop_front();
        }
    }
    return result;
}

void ShadowCache::collect(double time) {
    while (roundedPaths_.size() > 16) {
        roundedPaths_.pop_back();
    }
    roundedPaths_.remove_if([&](const auto &entry) { return entry.lastUse + 60 < time; });
    std::erase_if(explicitPaths_, [](const auto &entry) { return entry.first.expired(); });
    std::erase_if(rasters_, [](const auto &entry) { return entry.first.expired(); });
}

void ShadowCache::clear() {
    roundedPaths_.clear();
    explicitPaths_.clear();
    rasters_.clear();
}

} // namespace ipr::rendering
