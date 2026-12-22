//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "Bridge/Contents/IPRIntrinsicLayerContent.h"
#import "Bridge/IPRRenderContext+Private.h"
#include "Metal/Contents/ContentRegistry.h"

@implementation IPRIntrinsicLayerContent {
    std::shared_ptr<ipr::LayerContent> _content;
    /// The rasterizer behind the protocol's rendering callbacks; the renderer executes the content
    /// through its own rasterizer.
    std::shared_ptr<ipr::metal::ContentRasterizer> _rasterizer;
}

- (instancetype)_initWithCppContent:(std::shared_ptr<ipr::LayerContent>)content {
    self = [super init];
    if (self) {
        _content = std::move(content);
        ipr::bridge::registerContentBridge(self, _content.get());
    }
    return self;
}

- (void)dealloc {
    ipr::bridge::unregisterContentBridge(_content.get(), self);
}

- (std::shared_ptr<ipr::LayerContent>)_cppContent {
    return _content;
}

- (ipr::metal::ContentRasterizer &)_contentRasterizer {
    if (!_rasterizer) {
        _rasterizer = ipr::metal::rasterizerForContent(_content);
    }
    return *_rasterizer;
}

- (IPRRenderState)ipr_preparationState {
    return static_cast<IPRRenderState>(_content->preparationState());
}

- (CGSize)contentSizeForRenderScale:(CGFloat)renderScale {
    const auto size = _content->contentSize(renderScale);
    return CGSizeMake(size.width, size.height);
}

- (BOOL)renderContentToTexture:(id<MTLTexture>)texture atlasRect:(CGRect)atlasRect inContext:(IPRRenderContext *)context {
    return [self _contentRasterizer].render(texture, atlasRect, [context _cppRenderContext]);
}

@end
