//
//  Created by ktiays on 2026/9/20.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Foundation/Foundation.h>
#include <CoreGraphics/CoreGraphics.h>

/// Corner radii for a rounded rectangle.
/// Order: topLeft, bottomLeft, bottomRight, topRight (around the perimeter from top-left).
/// Left and right are physical directions in local coordinates, independent of layout direction.
typedef struct {
    CGFloat topLeft;
    CGFloat bottomLeft;
    CGFloat bottomRight;
    CGFloat topRight;
} IPRCornerRadii NS_SWIFT_NAME(CornerRadii);

NS_INLINE IPRCornerRadii IPRCornerRadiiMake(CGFloat topLeft, CGFloat bottomLeft, CGFloat bottomRight, CGFloat topRight) {
    return (IPRCornerRadii){ topLeft, bottomLeft, bottomRight, topRight };
}

NS_INLINE IPRCornerRadii IPRCornerRadiiMakeUniform(CGFloat radius) {
    return (IPRCornerRadii){ radius, radius, radius, radius };
}
