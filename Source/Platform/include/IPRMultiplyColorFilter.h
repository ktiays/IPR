//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>
#import "IPRColor.h"

#import "IPRBuiltInFilter.h"

NS_ASSUME_NONNULL_BEGIN

/// A filter that multiplies every texel of its input by a constant color.
///
/// The texel's premultiplied red, green, blue and alpha are multiplied, component by component,
/// by the color premultiplied by its own alpha: the color's alpha scales the texel's alpha and its
/// red, green and blue scale the straight color. The color's components are clamped to [0, 1] and
/// work on the input's stored values, in its RGB working space; convert a color from another
/// space before assigning it.
///
/// The output covers the input exactly; the filter neither grows the raster nor reads beyond
/// it. The input must be color; a distance field is rejected and the layer is not drawn. Opaque
/// white passes the input through unchanged.
NS_SWIFT_NAME(MultiplyColorFilter)
@interface IPRMultiplyColorFilter : IPRBuiltInFilter

- (instancetype)init;

/// The factor (straight alpha), each component clamped to [0, 1]. A color with a non-finite
/// component is ignored. Default: opaque white, which multiplies by one.
@property (nonatomic, assign) IPRColor color;

@end

NS_ASSUME_NONNULL_END
