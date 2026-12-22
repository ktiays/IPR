//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import "Bridge/Contents/IPRLayerContentBridge.h"
#import "Bridge/IPRRenderState.h"
#include "Metal/Contents/ContentRasterizer.h"
#include <memory>

NS_ASSUME_NONNULL_BEGIN

/// The content a layer owns intrinsically (`IPRShapeLayer`): a wrapper over
/// the Core content the layer created. The renderer draws that content through its own
/// rasterizer; the protocol's callbacks reach the same rasterizer for direct callers.
@interface IPRIntrinsicLayerContent : NSObject <IPRLayerContent, IPRContentPreparation, IPRCppContentBridge>

- (instancetype)_initWithCppContent:(std::shared_ptr<ipr::LayerContent>)content NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;

- (ipr::metal::ContentRasterizer &)_contentRasterizer;

@end

NS_ASSUME_NONNULL_END
