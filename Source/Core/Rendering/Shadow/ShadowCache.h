//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/Shadow/PathShadow.h"
#include <deque>
#include <list>
#include <map>
#include <memory>

namespace ipr::rendering {

/// Portable ownership and retention of ordinary shadow paths and CPU masks.
/// GPU images are backend objects keyed weakly by the returned raster.
class ShadowCache {
    public:
    std::shared_ptr<const Path>
    lookupRoundedRectPath(Rect bounds, CornerRadii radii, CornerCurve curve, double time);

    std::shared_ptr<const Path> pathForLayer(const std::shared_ptr<Layer> &layer);

    std::shared_ptr<const PathShadowRaster>
    rasterForPath(const std::shared_ptr<const Path> &path, float radius, float contentsScale, bool punchout);

    void collect(double time);

    void clear();

    private:
    struct RoundedPath {
        Rect bounds;
        CornerRadii radii;
        CornerCurve curve;
        double lastUse;
        std::shared_ptr<const Path> path;
    };

    struct RasterEntry {
        float radius;
        float contentsScale;
        bool punchout;
        std::shared_ptr<const PathShadowRaster> raster;
    };

    std::list<RoundedPath> roundedPaths_;
    std::map<std::weak_ptr<Layer>, std::shared_ptr<const Path>, std::owner_less<std::weak_ptr<Layer>>>
        explicitPaths_;
    std::map<std::weak_ptr<const Path>, std::deque<RasterEntry>, std::owner_less<std::weak_ptr<const Path>>>
        rasters_;
};

} // namespace ipr::rendering
