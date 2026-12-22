//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRLayerEncodedContent.h"
#import "Bridge/Contents/IPRLayerContent+Private.h"
#import "Bridge/Contents/IPRLayerContentBridge.h"
#include "Metal/Contents/ContentEncoder.h"
#include "Metal/PixelFormat.h"
#include "Scene/EncodedContent.h"

@interface IPRLayerEncodedContent () <IPRCppContentBridge>
@end

@implementation IPRLayerEncodedContent {
    std::shared_ptr<ipr::EncodedContent> _content;
}

+ (void)registerEncoderWithIdentifier:(NSString *)identifier
                               device:(id<MTLDevice>)device
                             textures:(NSArray<id<MTLTexture>> *)textures
                              handler:(IPRContentEncoderHandler)handler {
    ipr::metal::ContentEncoder encoder;
    for (id<MTLTexture> texture in textures) {
        encoder.textures.push_back(texture);
    }
    IPRContentEncoderHandler copied = [handler copy];
    encoder.encode = [copied](const ipr::metal::ContentEncoderArguments &arguments) {
        NSData *parameters = [NSData dataWithBytes:arguments.parameters->data() length:arguments.parameters->size()];
        copied(arguments.encoder, arguments.width, arguments.height, arguments.pixelFormat, parameters);
    };
    ipr::metal::registerContentEncoder(device, identifier.UTF8String, std::move(encoder));
}

+ (void)unregisterEncoderWithIdentifier:(NSString *)identifier device:(id<MTLDevice>)device {
    ipr::metal::unregisterContentEncoder(device, identifier.UTF8String);
}

- (instancetype)initWithEncoder:(NSString *)encoder {
    return [self _initWithCppContent:std::make_shared<ipr::EncodedContent>(encoder.UTF8String)];
}

- (instancetype)_initWithCppContent:(std::shared_ptr<ipr::LayerContent>)content {
    self = [super init];
    if (self) {
        _content = std::static_pointer_cast<ipr::EncodedContent>(std::move(content));
        ipr::bridge::registerContentBridge(self, _content.get());
        __weak IPRLayerEncodedContent *weakSelf = self;
        _content->addChangeObserver((__bridge const void *)self, [weakSelf](bool layoutOnly) {
            IPRLayerEncodedContent *bridge = weakSelf;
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

- (NSString *)encoder {
    return [NSString stringWithUTF8String:_content->encoder().c_str()];
}

- (MTLPixelFormat)pixelFormat {
    return ipr::metal::pixelFormat(_content->pixelFormat());
}

- (void)setPixelFormat:(MTLPixelFormat)pixelFormat {
    _content->setPixelFormat(ipr::metal::corePixelFormat(pixelFormat));
}

- (BOOL)isOpaque {
    return _content->alpha() == ipr::EncodedContentAlpha::Opaque;
}

- (void)setOpaque:(BOOL)opaque {
    _content->setAlpha(opaque ? ipr::EncodedContentAlpha::Opaque : ipr::EncodedContentAlpha::Premultiplied);
}

- (CGSize)drawableSize {
    const auto &size = _content->pixelSize();
    return size ? CGSizeMake(size->width, size->height) : CGSizeZero;
}

- (void)setDrawableSize:(CGSize)drawableSize {
    if (CGSizeEqualToSize(drawableSize, CGSizeZero)) {
        _content->setPixelSize(std::nullopt);
    } else {
        _content->setPixelSize(ipr::Size{drawableSize.width, drawableSize.height});
    }
}

- (CGFloat)scale {
    return _content->scale();
}

- (void)setScale:(CGFloat)scale {
    _content->setScale(scale);
}

- (NSData *)parameters {
    const auto &block = _content->parameters();
    return block ? [NSData dataWithBytes:block->data() length:block->size()] : [NSData data];
}

- (void)setParameters:(NSData *)parameters {
    _content->setParameters(parameters.bytes, parameters.length);
}

- (CGSize)contentSizeForRenderScale:(CGFloat)scale {
    const auto size = _content->contentSize(scale);
    return CGSizeMake(size.width, size.height);
}

/// An encoded content is drawn by its render task, never into a slot.
- (BOOL)renderContentToTexture:(id<MTLTexture>)texture atlasRect:(CGRect)rect inContext:(IPRRenderContext *)context {
    return NO;
}

@end
