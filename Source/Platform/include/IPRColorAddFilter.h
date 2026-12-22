//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>
#import "IPRColor.h"

#import "IPRBuiltInFilter.h"

NS_ASSUME_NONNULL_BEGIN

/// A filter that adds a constant color to every texel of its input.
///
/// The color, premultiplied by its own alpha, is scaled by the texel's alpha and added to the
/// texel's premultiplied color; the alpha is unchanged, so a transparent texel stays transparent
/// and the raster's empty margin is untouched. The sum is stored in a 16-bit normalized texture
/// and thus bounded to [0, 1]: a channel can reach 1 while the alpha stays below it, which then
/// adds to whatever the layer is drawn over. The color's components are clamped to [0, 1] and
/// work on the input's stored values, in its RGB working space; convert a color from another
/// space before assigning it.
///
/// The output covers the input exactly; the filter neither grows the raster nor reads beyond
/// it. The input must be color; a distance field is rejected and the layer is not drawn. A color
/// whose premultiplied value is zero passes the input through unchanged.
NS_SWIFT_NAME(ColorAddFilter)
@interface IPRColorAddFilter : IPRBuiltInFilter

- (instancetype)init;

/// The color to add (straight alpha), each component clamped to [0, 1]. A color with a non-finite
/// component is ignored. Default: transparent black, which adds nothing.
@property (nonatomic, assign) IPRColor color;

@end

NS_ASSUME_NONNULL_END
