//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRShapeLayer.h"
#import "Bridge/Contents/IPRIntrinsicLayerContent.h"

NS_ASSUME_NONNULL_BEGIN

/// The content of an `IPRShapeLayer`: the layer's path, rasterized by the engine.
@interface IPRShapeLayerContent : IPRIntrinsicLayerContent

- (instancetype)initWithLayer:(IPRShapeLayer *)layer;

@end

NS_ASSUME_NONNULL_END
