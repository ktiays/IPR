//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <CoreGraphics/CoreGraphics.h>
#import "IPRSDFEffect.h"

NS_ASSUME_NONNULL_BEGIN

/// Produces a displacement map along the field gradient. Use the SDF layer as the map source of an IPRDisplacementMapFilter.
NS_SWIFT_NAME(SDFGlassDisplacementEffect)
@interface IPRSDFGlassDisplacementEffect : IPRSDFEffect

- (instancetype)init;

/// The width of the displaced band inside the contour, in points. Default: 20.
@property (nonatomic) CGFloat height;

/// Controls the profile from a flat bevel (0) to a circle (1). Clamped to [0, 1] when drawn. Default: 1.
@property (nonatomic) CGFloat curvature;

/// The rotation of the displacement vectors, in radians. Default: 0.
@property (nonatomic) CGFloat angle;

/// The inset of the map's coverage from the contour, in points; negative values dilate it.
/// Default: 0.
@property (nonatomic) CGFloat maskOffset;

@end

NS_ASSUME_NONNULL_END
