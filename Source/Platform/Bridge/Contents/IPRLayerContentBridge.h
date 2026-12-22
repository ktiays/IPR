//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#import "include/IPRLayerContent.h"
#include "Scene/LayerContent.h"

@protocol IPRCppContentBridge <IPRLayerContent>
- (std::shared_ptr<ipr::LayerContent>)_cppContent;
- (instancetype)_initWithCppContent:(std::shared_ptr<ipr::LayerContent>)content;
@optional
/// Drops the textures of the rasterizer behind the protocol's direct rendering calls whose pixels
/// a frame that did not run was to write (`ContentRasterizer::discardUnrenderedTextures`).
- (void)_discardUnrenderedTextures;
@end

namespace ipr::bridge {
std::shared_ptr<ipr::LayerContent> content(id<IPRLayerContent> value);
id<IPRLayerContent> contentBridge(std::shared_ptr<ipr::LayerContent> value);
bool isBuiltInContent(id<IPRLayerContent> value);
void registerContentBridge(id<IPRLayerContent> bridge, const ipr::LayerContent *value);
void unregisterContentBridge(const ipr::LayerContent *value, id bridge);
} // namespace ipr::bridge
