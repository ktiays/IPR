//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/Shadow/PathShadow.h"
#include <vector>

namespace ipr::rendering {

struct ShadowPart {
    Rect frame;
    Rect textureRect;
    Rect sourceRect;
    bool solid = false;
};

std::optional<Rect> rectangularShadowPath(const Path &path, float radius);

std::vector<ShadowPart> shadowPathParts(const PathShadowRaster &raster, Point offset);

void appendShadowSurround(std::vector<ShadowPart> &parts, Rect quad, Rect clip);

} // namespace ipr::rendering
