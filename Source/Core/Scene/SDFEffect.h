//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Color.h"
#include <variant>

namespace ipr {

struct SDFVisualizationEffect {
    bool operator==(const SDFVisualizationEffect &) const = default;
};

struct SDFOutputEffect {
    double minimum = -10000;
    double maximum = 100;
    bool operator==(const SDFOutputEffect &) const = default;
};

struct SDFGlassDisplacementEffect {
    double height = 20;
    double curvature = 1;
    double angle = 0;
    double maskOffset = 0;
    bool operator==(const SDFGlassDisplacementEffect &) const = default;
};

struct SDFKeyFillHighlightEffect {
    Color keyColor = {1, 1, 1, 1};
    double keyHeightScale = 1;
    double keyHeightOffset = 0;
    double keySpreadScale = 1;
    double keySpreadOffset = 0;
    Color fillColor = {1, 1, 1, 1};
    double fillHeightScale = 1;
    double fillHeightOffset = 0;
    double fillSpreadScale = 1;
    double fillSpreadOffset = 0;
    double keyHeight = 20;
    double keyAngle = 1.5707963267948966;
    double keySpread = 3.141592653589793;
    double keyAmount = 0.5;
    double fillHeight = 20;
    double fillAngle = -1.5707963267948966;
    double fillSpread = 3.141592653589793;
    double fillAmount = 0.5;
    double diffuseHeightScale = 0;
    double diffuseAmountScale = 0;
    double diffuseSpreadScale = 0;
    double curvature = 1;
    bool global = false;
    bool operator==(const SDFKeyFillHighlightEffect &) const = default;
};

using SDFEffect = std::variant<SDFVisualizationEffect, SDFOutputEffect, SDFGlassDisplacementEffect, SDFKeyFillHighlightEffect>;

} // namespace ipr
