//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "IPRColor.h"

#import "IPRLayer.h"

NS_ASSUME_NONNULL_BEGIN

/// How a gradient layer maps its bounds to its color map.
typedef NS_ENUM(NSInteger, IPRGradientLayerType) {
    /// Along the line from the start point to the end point.
    IPRGradientLayerTypeAxial = 0,
    /// Outward from the start point, reaching the last color at the end point's offset on each axis.
    IPRGradientLayerTypeRadial = 1,
    /// Around the start point, from the direction of the end point.
    IPRGradientLayerTypeConic = 2,
} NS_SWIFT_NAME(GradientLayer.GradientType);

/// A layer that draws a color gradient over its bounds: under its content and sublayers and over
/// its background, rounded with its corner radii whether or not it clips to its bounds. Points are
/// unit coordinates of the bounds, (0, 0) at their origin (the top left) and (1, 1) at the far
/// corner. Fewer than two colors draw nothing.
NS_SWIFT_NAME(GradientLayer)
@interface IPRGradientLayer : IPRLayer

/// Default: `IPRGradientLayerTypeAxial`.
@property (nonatomic) IPRGradientLayerType type;

/// The number of colour stops. Default: 0.
@property (nonatomic, readonly) NSUInteger colorCount;

/// The straight colour of stop `index`, which must be below `colorCount`.
- (IPRColor)colorAtIndex:(NSUInteger)index NS_SWIFT_NAME(color(at:));

/// Replaces the stops' straight colours with `count` colours from `colors`.
- (void)setColors:(const IPRColor *_Nullable)colors count:(NSUInteger)count NS_SWIFT_NAME(setColors(_:count:));

/// Each stop's location in [0, 1], or nil for stops spread evenly (the default). Stops past the given
/// locations lie at 1.
@property (nonatomic, copy, nullable) NSArray<NSNumber *> *locations;

/// Each segment's timing curve as four numbers, the control points (c1x, c1y, c2x, c2y) of a cubic Bézier
/// from (0, 0) to (1, 1), or nil for linear segments (the default).
/// Segments past the given curves are linear; a trailing partial curve is ignored.
@property (nonatomic, copy, nullable) NSArray<NSNumber *> *interpolations;

/// Default: (0.5, 0).
@property (nonatomic) CGPoint startPoint;

/// Default: (0.5, 1).
@property (nonatomic) CGPoint endPoint;

/// Whether the colours are interpolated premultiplied by their alpha. Default: NO.
@property (nonatomic, getter=isPremultiplied) BOOL premultiplied;

/// The amplitude of the dither drawn over the gradient. Default: 1; 0 draws no dither.
@property (nonatomic) float noiseScale;

@end

NS_ASSUME_NONNULL_END
