//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>
#import "IPRColor.h"

#import "IPRBuiltInFilter.h"

NS_ASSUME_NONNULL_BEGIN

/// A filter that paints `color` scaled by a smooth function of its input's alpha.
///
/// Each texel's alpha is placed in the range from `start` to `end`, `t = (alpha - start) /
/// (end - start)` clamped to [0, 1], and the output is `color`, premultiplied by its alpha,
/// scaled by Schlick's gain of `t` with `amount` as the gain: `bias(x) = x / ((1 / amount - 2)
/// (1 - x) + 1)`, and the gain is `bias(2 t) / 2` below one half and `1 - bias(2 - 2 t) / 2`
/// above it. An amount of 0.5 is the straight line from `start` to `end`; smaller amounts pull
/// the curve towards a step at the middle of the range, which an amount of 0 reaches; larger
/// amounts flatten it around one half. At an amount of exactly 1, the output is one half inside
/// the range and zero at or beyond its ends. A reversed range (`start` above `end`) descends
/// with alpha; an empty range (`start` equal to `end`) paints nothing. The texel's own alpha is
/// used, so a hard edge stays hard: for an antialiased hard threshold see
/// `IPRAlphaThresholdFilter`.
///
/// Every texel of the raster is mapped, including transparent ones, so a `start` below zero
/// paints the raster's empty margin too. Parameters are used at full float precision as given.
///
/// The output covers the input exactly; the filter neither grows the raster nor reads beyond
/// it. The input must be color; a distance field is rejected and the layer is not drawn.
NS_SWIFT_NAME(AlphaSmoothThresholdFilter)
@interface IPRAlphaSmoothThresholdFilter : IPRBuiltInFilter

- (instancetype)init;

/// The alpha at which the output starts to rise. A non-finite value is ignored. Default: 0.25.
@property (nonatomic, assign) CGFloat start;

/// The alpha at which the output reaches the full color. A non-finite value is ignored.
/// Default: 0.75.
@property (nonatomic, assign) CGFloat end;

/// The gain reshaping the ramp, clamped to [0, 1]. A non-finite value is ignored. Default: 0.5,
/// a straight ramp.
@property (nonatomic, assign) CGFloat amount;

/// The color painted (straight alpha), each component clamped to [0, 1]. A color with a
/// non-finite component is ignored. Default: opaque black.
@property (nonatomic, assign) IPRColor color;

@end

NS_ASSUME_NONNULL_END
