//
//  Created by ktiays on 2026/1/29.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <CoreGraphics/CoreGraphics.h>

#import "IPRLayerContent.h"

NS_ASSUME_NONNULL_BEGIN

/// Layer content backed by a CGImage.
///
/// The image's logical size is its pixel size divided by `scale`, on every display. The content
/// is stored at `pixelSize * renderScale / scale` pixels; the last partial column/row of the atlas
/// slot is edge-replicated so every texel is initialised.
NS_SWIFT_NAME(LayerImageContent)
@interface IPRLayerImageContent : NSObject <IPRLayerContent>

- (instancetype)initWithCGImage:(CGImageRef _Nullable)cgImage;

/// Pixels per point of the image. Default: 1.
@property (nonatomic, assign) CGFloat scale;

@end

NS_ASSUME_NONNULL_END
