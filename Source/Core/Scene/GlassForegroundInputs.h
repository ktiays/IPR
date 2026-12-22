//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

namespace ipr {

struct GlassForegroundInputs {
    // Refraction.
    double refractionAmount = -150;
    double refractionHeight = 100;
    double refractionOffset = -10;
    double refractionAngle = 0;
    // Chromatic aberration.
    double aberrationAmount = -15;
    double aberrationHeight = 20;
    double aberrationOffset = 0;
    double aberrationAngle = 0;
    // Edge opacity ramp.
    double edgeStart = -4.5;
    double edgeEnd = -3;
    double edgeOpacityStart = 0;
    double edgeOpacityEnd = 1;

    bool operator==(const GlassForegroundInputs &) const = default;
};

} // namespace ipr
