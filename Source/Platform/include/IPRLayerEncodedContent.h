//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import "IPRLayerContent.h"

NS_ASSUME_NONNULL_BEGIN

/// Draws one encoded content's pixels into `encoder`, a render pass of one colour attachment of
/// `pixelFormat`, cleared and stored, whose viewport and scissor cover `width` × `height` pixels.
/// `parameters` is the content's parameter block. Runs on the thread that renders; it must not end the
/// encoder.
typedef void (^IPRContentEncoderHandler)(
    id<MTLRenderCommandEncoder> encoder,
    NSUInteger width,
    NSUInteger height,
    MTLPixelFormat pixelFormat,
    NSData *parameters
) NS_SWIFT_NAME(ContentEncoderHandler);

/// Layer content whose pixels client Metal code draws each frame: the Objective-C wrapper of
/// `ipr::EncodedContent`. A renderer runs the encoder registered under `encoder` for the
/// renderer's device in a render pass of its own, then composites the result like any layer
/// content, so masks, filters, and mesh transforms apply to it.
NS_SWIFT_NAME(LayerEncodedContent)
@interface IPRLayerEncodedContent : NSObject <IPRLayerContent>

- (instancetype)init NS_UNAVAILABLE;
- (instancetype)initWithEncoder:(NSString *)encoder NS_SWIFT_NAME(init(encoder:));

/// Registers `handler` as the encoder named `identifier` for renderers on `device`. Pipelines and
/// textures are made before registering; `textures` lists those the handler reads.
+ (void)registerEncoderWithIdentifier:(NSString *)identifier
                               device:(id<MTLDevice>)device
                             textures:(NSArray<id<MTLTexture>> *)textures
                              handler:(IPRContentEncoderHandler)handler
    NS_SWIFT_NAME(registerEncoder(identifier:device:textures:handler:));

+ (void)unregisterEncoderWithIdentifier:(NSString *)identifier device:(id<MTLDevice>)device
    NS_SWIFT_NAME(unregisterEncoder(identifier:device:));

@property (nonatomic, readonly, copy) NSString *encoder;

/// BGRA8Unorm (the default), RGB10A2Unorm, RG16Float (luminance and alpha) or RGBA16Float; another
/// format is ignored.
@property (nonatomic, assign) MTLPixelFormat pixelFormat;

/// YES draws every pixel opaque. Default NO.
@property (nonatomic, assign, getter=isOpaque) BOOL opaque;

/// The drawn size in pixels; CGSizeZero (the default) follows the layer's bounds at the render scale.
@property (nonatomic, assign) CGSize drawableSize;

/// Pixels per point of an explicit drawable size. Default 1.
@property (nonatomic, assign) CGFloat scale;

/// The block the next frame draws with; replacing it redraws the layer.
@property (nonatomic, copy) NSData *parameters;

@end

NS_ASSUME_NONNULL_END
