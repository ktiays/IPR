//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>

#import "IPRColorMatrix.h"
#import "IPRBuiltInFilter.h"
#import "IPRLayer.h"

NS_ASSUME_NONNULL_BEGIN

/// A filter that draws what lies beneath a layer mapped through a color matrix, in the shape of the
/// layer's own content.
///
/// The color beneath, `d`, is unpremultiplied (its color divided by its alpha, floored at 10^-6),
/// the matrix maps its straight red, green, blue and alpha plus a constant one to new straight
/// channels, the new alpha is clamped to [0, 1] and the color is premultiplied by it; the result
/// is then scaled by the coverage's alpha. With a `clampLimit` above zero the straight result is
/// then limited: each channel is clamped to [-0.75, clampLimit] (preserving negative extended-sRGB
/// wide-gamut headroom), or, with `preservesHue`, all three
/// channels are scaled together so the largest one meets the limit.
///
/// On an ordinary layer the filter must be the layer's only filter. The layer's content and sublayers
/// are rendered together as the coverage and are not drawn themselves: only their alpha matters, so
/// their color plays no part. The result composites source-over. `d` is what the surface the layer
/// is drawn into holds beneath it; with `backdropAware` it is the backdrop composited through every
/// surface beneath the layer, so the layer shows the mapped backdrop wherever it is drawn: inside a
/// filtered or grouped ancestor, a portal's replay or an offscreen group. The layer's opacity scales
/// the result linearly wherever it is drawn. A vibrant color matrix among other filters of an
/// ordinary layer is not supported; the layer draws nothing.
///
/// On an `IPRBackdropLayer` the filter maps the capture beneath the layer as a whole, and the layer's
/// sublayers draw over the result.
///
/// The input must be color; a distance field is rejected and the layer is not drawn.
NS_SWIFT_NAME(VibrantColorMatrixFilter)
@interface IPRVibrantColorMatrixFilter : IPRBuiltInFilter

- (instancetype)init;

/// The matrix applied to the input. A matrix with a non-finite entry is ignored. Default: identity.
@property (nonatomic, assign) IPRColorMatrix colorMatrix;

/// The greatest straight channel value the mapped color may reach; zero disables the limit.
/// A negative or non-finite value is ignored. Default: 0.
@property (nonatomic, assign) CGFloat clampLimit;

/// Whether the limit scales all three channels together instead of cutting each. Default: NO.
@property (nonatomic, assign) BOOL preservesHue;

/// On an ordinary layer, whether the matrix maps the backdrop composited through every surface
/// beneath the layer instead of what the surface the layer is drawn into holds. Default: NO.
@property(nonatomic, assign) BOOL backdropAware;

@end

NS_ASSUME_NONNULL_END
