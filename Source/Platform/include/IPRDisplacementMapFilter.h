//
//  Created by ktiays on 2026/9/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import "IPRBuiltInFilter.h"
#import "IPRLayer.h"

NS_ASSUME_NONNULL_BEGIN

/// Warps a color raster using a descendant layer's rendered displacement map.
/// At each output point p, reads the input at p + amount * clamp(map.rg, -1, 1), then
/// multiplies premultiplied RGBA by clamp(map.b, 0, 1). Zero RG is neutral, not 0.5.
/// The map is sampled in its layer coordinates; outside its frame it is zero (no output).
/// Map values are used as stored, without unpremultiplication or color conversion.
/// An `IPRSDFLayer` with an `IPRSDFGlassDisplacementEffect` generates a signed glass map.
/// Custom maps may supply an RGBA16Float texture; ordinary color maps give positive vectors.
/// Output bounds do not grow. Color input is extended at its raster edge, including on a
/// backdrop whose capture grows by abs(amount). The map must be a bound descendant and is
/// consumed rather than drawn. A missing or empty map draws nothing. Zero amount still masks.
NS_SWIFT_NAME(DisplacementMapFilter)
@interface IPRDisplacementMapFilter : IPRBuiltInFilter

- (instancetype)init;

/// Non-finite numeric assignments are ignored.
/// Required bound map layer. Default: nil. Must produce color or data, not a raw field
/// (`IPRSDFOutputEffect`).
@property (nonatomic, strong, nullable) IPRLayer *map;
/// Maximum displacement per axis in points. Negative amounts reverse direction. Default: 0.
@property (nonatomic) CGFloat amount;
/// The neutral map value per axis (offset that produces zero displacement). Carried but not yet
/// drawn. Default: (0, 0).
@property (nonatomic) CGPoint offset;

@end

NS_ASSUME_NONNULL_END
