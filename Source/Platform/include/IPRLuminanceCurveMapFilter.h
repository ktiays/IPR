//
//  Created by ktiays on 2026/11/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#import "IPRBuiltInFilter.h"

NS_ASSUME_NONNULL_BEGIN

/// Maps the saturated Rec. 709 luminance (0.2126, 0.7152, 0.0722) of each unpremultiplied texel
/// through a 1D cubic Bezier curve defined by four scalar control values (`values`) and mixes the
/// mapped luminance into the unpremultiplied RGB channels by `amount`.
NS_SWIFT_NAME(LuminanceCurveMapFilter)
@interface IPRLuminanceCurveMapFilter : IPRBuiltInFilter

- (instancetype)init;

/// Four control points (`NSNumber` doubles) of the cubic Bezier luminance curve; default
/// `@[@0, @(1.0 / 3.0), @(2.0 / 3.0), @1]`. Assignments with fewer than four finite numbers are
/// ignored.
@property(nonatomic, copy) NSArray<NSNumber *> *values;

/// Mix factor from original RGB (0, identity) to curve-mapped grayscale luminance (1). Default: 0.
@property(nonatomic, assign) CGFloat amount;

@end

NS_ASSUME_NONNULL_END
