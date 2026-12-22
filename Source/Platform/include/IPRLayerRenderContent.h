//
//  Created by ktiays on 2025/10/31.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <CoreGraphics/CoreGraphics.h>
#import "IPRContentEncoding.h"

@class IPRLayer;

NS_ASSUME_NONNULL_BEGIN

/// Represents a rectangular region of a texture ready for compositing into a render target.
///
/// Coordinate contract:
/// - `frame` is in the *current render target's* point space (absolute; the target's top-left is (0,0)).
///   It may have been cropped by clipping.
/// - `atlasRect` is the normalised UV rect that maps onto `frame`. It is cropped together with `frame`.
/// - `sampleRect` is the normalised UV rect of the full, initialised source region (an atlas slot or the
///   valid region of an offscreen texture). It is never cropped. Samplers clamp to it so neighbouring
///   regions are never read.
NS_SWIFT_NAME(LayerRenderContent)
@interface IPRLayerRenderContent : NSObject <NSCopying>

/// The layer whose content or composited result this represents.
@property (nonatomic, weak, readonly, nullable) IPRLayer *layer;

/// The texture holding the region.
@property (nonatomic, strong, readonly) id<MTLTexture> texture;

/// Position and size in the current render target's point space.
@property (nonatomic, assign, readonly) CGRect frame;

/// Opacity applied when compositing (0.0 to 1.0).
@property (nonatomic, assign, readonly) CGFloat opacity;

/// Normalised UV rect mapped onto `frame`.
@property (nonatomic, assign, readonly) CGRect atlasRect;

/// Normalised UV rect of the full initialised source region; never cropped.
@property (nonatomic, assign, readonly) CGRect sampleRect;

/// Encoding of the texels in `sampleRect`.
@property (nonatomic, assign, readonly) IPRContentEncoding encoding;

@end

NS_ASSUME_NONNULL_END
