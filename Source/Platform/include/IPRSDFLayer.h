//
//  Created by ktiays on 2026/2/1.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Foundation/Foundation.h>

#import "IPRLayer.h"
#import "IPRSDFEffect.h"
#import "IPRSDFVisualizationEffect.h"
#import "IPRSDFOutputEffect.h"
#import "IPRSDFGlassDisplacementEffect.h"
#import "IPRSDFKeyFillHighlightEffect.h"
#import "IPRSDFElementLayer.h"

NS_ASSUME_NONNULL_BEGIN

/// Combines the rounded rectangles supplied by descendant IPRSDFElementLayers in drawing order.
/// An element's own sublayers are skipped. Overlapping elements use the angle-weighted union
/// set by smoothness, then gaussianRadius blurs the field. The effect draws from the result.
/// IPRSDFOutputEffect exposes the field to dependent filters. Opacity leaves distances unchanged.
NS_SWIFT_NAME(SDFLayer)
@interface IPRSDFLayer : IPRLayer

/// Smooth union width in points. The blend scales by (1 − cos θ) / 2 for the angle between gradients. Zero selects the regular union. Non-finite values are treated as zero. Default: 0.
@property (nonatomic) CGFloat smoothness;

/// Standard deviation of the field's Gaussian blur, in points. It rounds corners and can join nearby shapes. Negative and non-finite values are treated as zero. Default: 0.
@property (nonatomic) CGFloat gaussianRadius;

/// Signed offset in points applied to the field before drawing the effect. Non-finite values are treated as zero. Default: 0.
@property (nonatomic) CGFloat effectOffset;

/// What the layer draws of its field, copied on assignment. Assigning nil restores the default,
/// an `IPRSDFVisualizationEffect`. Reading returns a new object equal to the effect in use.
@property (nonatomic, copy, null_resettable) IPRSDFEffect *effect;

@end

NS_ASSUME_NONNULL_END
