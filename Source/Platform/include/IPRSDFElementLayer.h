//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Foundation/Foundation.h>

#import "IPRLayer.h"

NS_ASSUME_NONNULL_BEGIN

/// How an element combines with the preceding field.
typedef NS_ENUM(NSInteger, IPRSDFElementOperation) {
    /// The element is united with the field (`smoothness` of the enclosing `IPRSDFLayer`).
    IPRSDFElementOperationUnion = 0,
    /// The element is cut out of the field.
    IPRSDFElementOperationSubtraction = 1,
} NS_SWIFT_NAME(SDFElementOperation);

/// Contributes one rounded rectangle to the nearest enclosing IPRSDFLayer. The field uses
/// this layer's bounds, corner radii, corner curve, and affine placement. A projective placement
/// leaves the field undrawn. The element contributes no independent color content.
NS_SWIFT_NAME(SDFElementLayer)
@interface IPRSDFElementLayer : IPRLayer

/// How the element combines with the field drawn before it. Other values raise
/// NSInvalidArgumentException. Default: `IPRSDFElementOperationUnion`.
@property (nonatomic) IPRSDFElementOperation operation;

/// How far the field's gradient turns toward the element's elliptical radial direction (x, y ×
/// width / height): 0 keeps the contour's normal, 1 the radial direction. Non-finite values are
/// treated as zero. Default: 0.
@property (nonatomic) CGFloat gradientOvalization;

/// Treats the element as filled for hit testing. Default: NO.
@property (nonatomic) BOOL hitTestsAsFill;

@end

NS_ASSUME_NONNULL_END
