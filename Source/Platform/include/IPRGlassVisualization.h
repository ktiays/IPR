//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include <stdint.h>
#import "IPRAPIAttributes.h"

/// Debug outputs of `IPRGlassBackgroundFilter` that replace the refracted color. Every mode is
/// premultiplied by the shape's coverage, so it composites like the refracted output.
typedef enum IPR_OPEN_ENUM IPR_SWIFT_NAME(GlassVisualization) IPRGlassVisualization : intptr_t {
    /// The refracted input.
    IPRGlassVisualizationNone = 0,
    /// Offset length as grey, divided by abs(innerRefraction.amount); zero when disabled.
    IPRGlassVisualizationOffsetMagnitude = 1,
    /// The optical outward direction, including ovalization and smooth-union attenuation, mapped from
    /// [-1, 1] to [0, 1] in red and green; blue is 0.5. Amount controls the offset's sign.
    IPRGlassVisualizationOffsetDirection = 2,
} IPRGlassVisualization;
