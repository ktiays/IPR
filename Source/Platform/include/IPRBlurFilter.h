//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>

#import "IPRBuiltInFilter.h"

NS_ASSUME_NONNULL_BEGIN

/// A filter that applies a Gaussian blur to its input.
///
/// The blur reaches `3 * radius` points around every pixel. On an ordinary layer the output grows
/// by that reach so the halo is drawn in full (see `-[IPRFilter outputBoundsForInputBounds:]`);
/// with `clipToBounds` the halo is cropped to the bounds and the edges fade against transparency.
///
/// On an `IPRBackdropLayer` the input is the capture beneath the layer, dilated by the same reach
/// (see `-[IPRFilter inputMargin]`), so the blurred window blends with what surrounds it instead
/// of fading at its edges. Where the capture stops at the target's edge the edge texels are
/// extended. Place the blur first in a backdrop layer's chain: a filter before it hands over a
/// plain raster without the margin, and the blur then extends the raster's edges instead.
///
/// The input must be color; a distance field is rejected and the layer is not drawn. When the
/// blur is below half a pixel the input passes through unchanged.
/// Blur quality level ("low", "high", or default).
typedef NS_ENUM(NSUInteger, IPRBlurQuality) {
    IPRBlurQualityDefault,
    IPRBlurQualityLow,
    IPRBlurQualityHigh,
} NS_SWIFT_NAME(BlurQuality);

/// Bit depth of the blur's intermediate pyramid levels ("medium", "high", or default).
typedef NS_ENUM(NSUInteger, IPRBlurIntermediateBitDepth) {
    IPRBlurIntermediateBitDepthDefault,
    IPRBlurIntermediateBitDepthMedium,
    IPRBlurIntermediateBitDepthHigh,
} NS_SWIFT_NAME(BlurIntermediateBitDepth);

NS_SWIFT_NAME(BlurFilter)
@interface IPRBlurFilter : IPRBuiltInFilter

- (instancetype)init;

/// The Gaussian blur's standard deviation, in points; 0 disables the blur. Default: 8.
@property (nonatomic, assign) CGFloat radius;
/// Optional bounding rectangle in layer coordinates within which edge texels are extended.
/// `CGRectNull` (the default) leaves the blur unbounded. Non-finite rectangles are ignored.
@property (nonatomic, assign) CGRect inputBounds;
/// Whether the blur is bounded by the layer's bounds with edge texels extended. Default: NO.
@property (nonatomic, assign) BOOL hardEdges;
/// Whether the blur is bounded by the layer's bounds and divided by its coverage. Default: NO.
@property (nonatomic, assign) BOOL normalizesEdges;
/// Blur quality preset. Default: `IPRBlurQualityDefault`.
@property (nonatomic, assign) IPRBlurQuality quality;
/// Intermediate level bit depth. Default: `IPRBlurIntermediateBitDepthDefault`.
@property (nonatomic, assign) IPRBlurIntermediateBitDepth intermediateBitDepth;

@end

NS_ASSUME_NONNULL_END
