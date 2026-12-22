//
//  Created by ktiays on 2026/9/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <stdbool.h>
#import "IPRAPIAttributes.h"

/// Straight (unpremultiplied) RGBA components in the input RGB working space.
/// Components are floats; conversion to GPU vectors is an implementation detail.
typedef struct IPR_SWIFT_NAME(RGBAColor) IPRColor {
    float red;
    float green;
    float blue;
    float alpha;
} IPRColor;

static inline IPRColor IPRColorMake(float red, float green, float blue, float alpha) {
    IPRColor color = {red, green, blue, alpha};
    return color;
}

static inline bool IPRColorEqualToColor(IPRColor a, IPRColor b) {
    return a.red == b.red && a.green == b.green && a.blue == b.blue && a.alpha == b.alpha;
}
