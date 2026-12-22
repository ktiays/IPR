//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>
#import "IPRColor.h"

#import "IPRBuiltInFilter.h"

NS_ASSUME_NONNULL_BEGIN

/// A filter that paints `color` where its input's alpha exceeds `amount` and nothing elsewhere,
/// with a one-pixel antialiased edge.
///
/// Each output pixel is `color`, premultiplied by its alpha, scaled by the pixel's coverage. The
/// coverage comes from the input's alpha sampled at the pixel's four corners (the mean of the four
/// texels around each corner; beyond the raster the edge texels repeat), each corner counting as
/// above when its alpha is strictly greater than `amount`, and the crossing on each pixel edge
/// found by linear interpolation between its corners:
///
///   - one corner above: the right triangle at that corner, half the product of the two edge
///     fractions above the threshold;
///   - one corner below: the square minus the right triangle at that corner, one minus half the
///     product of the two edge fractions below the threshold;
///   - two adjacent corners above: the trapezoid between the two crossing edges, the mean of
///     their fractions above the threshold;
///   - two diagonal corners above: one half;
///   - none or all: nothing or the whole pixel.
///
/// So a straight edge whose alpha steps from below to above the threshold between two texel
/// columns covers the two neighbouring pixels linearly, and a hard-edged shape keeps its silhouette
/// with one pixel of antialiasing. An amount of 0 selects every texel with any alpha, and an
/// amount at or above 1 selects nothing. The threshold amount is evaluated at float precision.
///
/// The output covers the input exactly; the filter neither grows the raster nor reads beyond
/// it. The input must be color; a distance field is rejected and the layer is not drawn.
NS_SWIFT_NAME(AlphaThresholdFilter)
@interface IPRAlphaThresholdFilter : IPRBuiltInFilter

- (instancetype)init;

/// The alpha above which the input counts as inside. A non-finite amount is ignored. Default: 0.5.
@property (nonatomic, assign) CGFloat amount;

/// The color painted inside (straight alpha), each component clamped to [0, 1]. A color with a
/// non-finite component is ignored. Default: opaque black.
@property (nonatomic, assign) IPRColor color;

@end

NS_ASSUME_NONNULL_END
