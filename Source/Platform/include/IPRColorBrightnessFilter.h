//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>

#import "IPRBuiltInFilter.h"

NS_ASSUME_NONNULL_BEGIN

/// A filter that adds a constant brightness offset to the red, green, and blue channels of each texel.
///
/// `amount`, scaled by the texel's alpha, is added to the texel's premultiplied red, green and
/// blue; the alpha is unchanged, so a transparent texel stays transparent. A negative amount
/// darkens. The sum is stored in a 16-bit normalized texture and thus bounded to [0, 1]: a
/// positive amount can push a channel to 1 while the alpha stays below it, which then adds to
/// whatever the layer is drawn over, and a negative amount stops at 0. The amount works on the
/// input's stored values, in its RGB working space.
///
/// The output covers the input exactly; the filter neither grows the raster nor reads beyond
/// it. The input must be color; a distance field is rejected and the layer is not drawn. A zero
/// amount passes the input through unchanged (default: 0).
NS_SWIFT_NAME(ColorBrightnessFilter)
@interface IPRColorBrightnessFilter : IPRBuiltInFilter

- (instancetype)init;

/// The value added to each color channel per unit of alpha. A non-finite amount is ignored.
/// Default: 0.
@property (nonatomic, assign) CGFloat amount;

@end

NS_ASSUME_NONNULL_END
