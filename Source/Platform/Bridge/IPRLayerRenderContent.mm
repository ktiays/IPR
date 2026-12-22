//
//  Created by ktiays on 2025/10/31.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#import "Bridge/IPRLayerRenderContent+Private.h"
#import "Bridge/IPRLayer+Private.h"

@implementation IPRLayerRenderContent

- (instancetype)init {
    return [self _initWithCppContent:std::make_shared<ipr::metal::RenderContent>()];
}

- (instancetype)_initWithCppContent:(std::shared_ptr<ipr::metal::RenderContent>)content {
    self = [super init];
    if (self) {
        _cppContent = std::move(content);
    }
    return self;
}

- (id)copyWithZone:(NSZone *)zone {
    IPRLayerRenderContent *copy = [[IPRLayerRenderContent allocWithZone:zone] init];
    *copy->_cppContent = *_cppContent;
    return copy;
}

- (void)_setLayer:(IPRLayer *)layer {
    _cppContent->layer = layer ? [layer _cppLayer] : nullptr;
}

- (std::shared_ptr<ipr::metal::RenderContent>)_cppRenderContent {
    return _cppContent;
}

- (IPRLayer *)layer {
    const auto layer = _cppContent->layer.lock();
    return layer ? [IPRLayer _existingBridgeForCppLayer:layer.get()] : nil;
}

- (id<MTLTexture>)texture {
    return ipr::metal::texture(_cppContent->surface);
}

- (CGRect)frame {
    return ipr::metal::rect(_cppContent->frame);
}

- (CGFloat)opacity {
    return _cppContent->opacity;
}

- (CGRect)atlasRect {
    return ipr::metal::rect(_cppContent->atlasRect);
}

- (CGRect)sampleRect {
    return ipr::metal::rect(_cppContent->sampleRect);
}

- (IPRContentEncoding)encoding {
    return ipr::bridge::objcEncoding(_cppContent->encoding);
}

- (IPRSubcontentRegion)regionWithRenderScale:(CGFloat)renderScale {
    return ipr::metal::contentRegion(*_cppContent, renderScale);
}

@end
