//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>

#import "IPRBuiltInFilter.h"
#import "IPRLayer.h"

NS_ASSUME_NONNULL_BEGIN

/// Blurs each input pixel by a radius controlled by the rendered alpha of a mask layer.
/// The filter builds a prefiltered mip chain and samples it at 1.6 times the effective radius
/// in pixels. Opaque mask pixels apply full blur and transparent pixels leave the input sharp.
/// The mask must be a descendant bound as a source. A zero radius and no fill passes the input
/// through unchanged. A filter that needs a mask draws nothing when the mask is missing.
///
/// The output spans the input raster. With normalizesEdges, divide color by the blurred alpha
/// with a floor of 0.001 and set alpha to one. With fade, multiply by a ramp that starts at zero
/// where the mask is transparent. The input and mask must both be color rasters.
NS_SWIFT_NAME(VariableBlurFilter)
@interface IPRVariableBlurFilter : IPRBuiltInFilter

- (instancetype)init;

/// The blur's radius, in points. Negative values count as zero and a non-finite value is ignored.
/// Default: 8.
@property (nonatomic, assign) CGFloat radius;

/// The layer whose rendered alpha scales the blur at each pixel. It must be a descendant of the
/// filtered layer and is not drawn. Default: nil, with which the filter draws nothing unless its
/// radius and fill are zero; an opaque mask blurs the whole input at full strength.
@property (nonatomic, strong, nullable) IPRLayer *mask;

/// Whether the blurred color is divided by the blurred alpha and the whole raster made opaque.
/// Default: NO.
@property (nonatomic, assign) BOOL normalizesEdges;

/// Whether nothing is drawn where the mask is transparent. Default: NO.
@property (nonatomic, assign) BOOL fade;

/// The blur fill's radius in points: the chain read again at this radius, not scaled by the mask,
/// is blended over the variable blur on straight colors by darken and lighten together (their
/// opacities divided by their sum when it exceeds one), then by normal. Default: 0, no fill.
@property (nonatomic, assign) CGFloat fillRadius;

/// Lighten blend opacity for blur fill, clamped to [0, 1]. Default: 0.
@property (nonatomic, assign) CGFloat fillLightenOpacity;

/// Darken blend opacity for blur fill, clamped to [0, 1]. Default: 0.
@property (nonatomic, assign) CGFloat fillDarkenOpacity;

/// Normal blend opacity for blur fill, clamped to [0, 1]. Default: 0.
@property (nonatomic, assign) CGFloat fillNormalOpacity;

/// The layer whose rendered alpha weights the three fill opacities at each pixel, bound like
/// `mask`; it may be the same layer. Default: nil, which weights them by one everywhere.
@property (nonatomic, strong, nullable) IPRLayer *fillMask;

@end

NS_ASSUME_NONNULL_END
