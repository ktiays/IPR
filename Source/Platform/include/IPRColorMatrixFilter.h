//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>

#import "IPRColorMatrix.h"
#import "IPRBuiltInFilter.h"

NS_ASSUME_NONNULL_BEGIN

/// A filter that multiplies every texel of its input by a 4 x 5 color matrix.
///
/// Each texel is unpremultiplied (a transparent texel counts as black), the matrix maps its
/// straight red, green, blue and alpha plus a constant one to new straight channels, the new alpha
/// is clamped to [0, 1], and the color is premultiplied by it. The matrix works on the input's
/// stored values, in its RGB working space. The straight color is not clamped, so a channel can
/// exceed the new alpha (it then adds to whatever it is drawn over); the premultiplied output is
/// stored in a 16-bit normalized texture and thus bounded to [0, 1].
///
/// The matrix reaches every texel of the layer's raster, including transparent ones: a constant
/// alpha term (`m45`) tints the whole raster, which is the layer's bounding box (bounds, content
/// and overflowing sublayers, grown by the chain's output extent). The output covers the input
/// exactly; the filter neither grows the raster nor reads beyond it.
///
/// The input must be color; a distance field is rejected and the layer is not drawn. The identity
/// matrix passes the input through unchanged.
NS_SWIFT_NAME(ColorMatrixFilter)
@interface IPRColorMatrixFilter : IPRBuiltInFilter

- (instancetype)init;

/// The matrix applied to the input. A matrix with a non-finite entry is ignored. Default: identity.
@property (nonatomic, assign) IPRColorMatrix colorMatrix;
/// Whether the matrix maps the premultiplied values as stored instead of straight values. Default: NO.
@property (nonatomic, assign) BOOL premultipliedValues;

@end

NS_ASSUME_NONNULL_END
