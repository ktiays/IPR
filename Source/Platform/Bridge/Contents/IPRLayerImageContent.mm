//
//  Created by ktiays on 2025/10/29.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#import "include/IPRLayerImageContent.h"
#import "Bridge/Contents/IPRAppleImageSource.h"
#import "Bridge/Contents/IPRLayerContent+Private.h"
#import "Bridge/Contents/IPRLayerContentBridge.h"
#import "Bridge/IPRRenderContext+Private.h"
#include "Scene/ImageContent.h"
#include "Metal/Contents/ContentRegistry.h"
#include <algorithm>
#include <cmath>

@interface IPRLayerImageContent () <IPRCppContentBridge>
@end

@implementation IPRLayerImageContent {
    std::shared_ptr<ipr::ImageContent> _content;
    /// The rasterizer behind the protocol's direct rendering calls; the renderer executes this
    /// content through its own rasterizer.
    std::shared_ptr<ipr::metal::ContentRasterizer> _rasterizer;
}
- (instancetype)init {
    return [self initWithCGImage:nullptr];
}
- (instancetype)initWithCGImage:(CGImageRef)image {
    return [self _initWithCppContent:std::make_shared<ipr::ImageContent>(image ? std::make_shared<ipr::bridge::AppleImageSource>(image) : nullptr)];
}
- (instancetype)_initWithCppContent:(std::shared_ptr<ipr::LayerContent>)content {
    self = [super init];
    if (self) {
        _content = std::dynamic_pointer_cast<ipr::ImageContent>(content);
        ipr::bridge::registerContentBridge(self, _content.get());
        __weak IPRLayerImageContent *weakSelf = self;
        _content->addChangeObserver((__bridge const void *)self, [weakSelf](bool layoutOnly) {
            IPRLayerImageContent *bridge = weakSelf;
            if (bridge) {
                [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:bridge
                                                                 userInfo:layoutOnly ? @{IPRContentLayoutOnlyKey: @YES} : nil];
            }
        });
    }
    return self;
}
- (void)dealloc {
    ipr::bridge::unregisterContentBridge(_content.get(), self);
    _content->removeChangeObserver((__bridge const void *)self);
}
- (std::shared_ptr<ipr::LayerContent>)_cppContent {
    return _content;
}
- (CGFloat)scale {
    return _content->scale();
}
- (void)setScale:(CGFloat)scale {
    _content->setScale(scale);
}
- (CGSize)contentSizeForRenderScale:(CGFloat)scale {
    const auto size = _content->contentSize(scale);
    return CGSizeMake(size.width, size.height);
}
- (CGSize)rasterSizeForRenderScale:(CGFloat)scale {
    const auto size = _content->rasterSize(scale);
    return CGSizeMake(size.width, size.height);
}
- (ipr::metal::ContentRasterizer &)_contentRasterizer {
    if (!_rasterizer) {
        _rasterizer = ipr::metal::rasterizerForContent(_content);
    }
    return *_rasterizer;
}
- (BOOL)renderContentToTexture:(id<MTLTexture>)texture atlasRect:(CGRect)rect inContext:(IPRRenderContext *)context {
    return [self _contentRasterizer].render(texture, rect, [context _cppRenderContext]);
}
- (id<MTLTexture>)standaloneTextureForTargetPixelSize:(CGSize)size inContext:(IPRRenderContext *)context {
    return [self _contentRasterizer].standaloneTexture(size, [context _cppRenderContext]);
}
- (void)_discardUnrenderedTextures {
    if (_rasterizer) {
        _rasterizer->discardUnrenderedTextures();
    }
}
- (NSString *)description {
    auto source = std::dynamic_pointer_cast<const ipr::bridge::AppleImageSource>(_content->source());
    return [NSString stringWithFormat:@"<IPRLayerImageContent: %p; %@; scale %.2f>", self, source ? source->image() : nullptr, _content->scale()];
}
@end
