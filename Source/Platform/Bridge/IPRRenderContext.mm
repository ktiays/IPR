//
//  Created by ktiays on 2025/10/29.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#import "Bridge/IPRRenderContext+Private.h"

@implementation IPRRenderContext {
    ipr::metal::RenderContext _cppContext;
}

+ (instancetype)_contextWithCppContext:(const ipr::metal::RenderContext &)context {
    IPRRenderContext *wrapper = [[self alloc] init];
    wrapper->_cppContext = context;
    return wrapper;
}

- (ipr::metal::RenderContext &)_cppRenderContext {
    return _cppContext;
}

- (id)copy {
    IPRRenderContext *context = [[IPRRenderContext alloc] init];
    [context _cppRenderContext] = _cppContext;
    return context;
}

- (CGSize)drawableSize {
    return CGSizeMake(_cppContext.drawablePixelSize.width, _cppContext.drawablePixelSize.height);
}

- (CGSize)size {
    return CGSizeMake(_cppContext.targetSize.width, _cppContext.targetSize.height);
}

- (CGFloat)renderScale {
    return _cppContext.renderScale;
}

- (CGFloat)opacity {
    return _cppContext.opacity;
}

- (id<MTLDevice>)device {
    return _cppContext.device;
}

- (id<MTLCommandQueue>)commandQueue {
    return _cppContext.commandQueue;
}

- (id<MTLCommandBuffer>)currentCommandBuffer {
    return _cppContext.currentCommandBuffer;
}

- (id<MTLRenderCommandEncoder>)currentRenderCommandEncoder {
    // Inside a content's or filter's callback recording is suspended, so a pass open on this
    // context is an immediately encoded one; a recorded pass has no native encoder.
    return _cppContext.currentRenderTask.immediateEncoder();
}

- (id<MTLBuffer>)fullScreenQuadBuffer {
    return _cppContext.fullScreenQuadBuffer;
}

- (id<MTLTexture>)acquireDrawableSizeTextureWithDescriptor:(IPRTextureDescriptor *)descriptor {
    // External providers may upload with replaceRegion:, so bridge textures keep host access;
    // the renderer's own intermediates are private.
    return _cppContext.acquireTemporaryTexture(
        (size_t)_cppContext.drawablePixelSize.width,
        (size_t)_cppContext.drawablePixelSize.height,
        descriptor.pixelFormat,
        descriptor.usage,
        {.cpuWritable = true}
    );
}

- (id<MTLTexture>)acquireTemporaryTextureWithWidth:(NSUInteger)width
                                         height:(NSUInteger)height
                                    pixelFormat:(MTLPixelFormat)pixelFormat
                                          usage:(MTLTextureUsage)usage {
    return _cppContext.acquireTemporaryTexture(width, height, pixelFormat, usage, {.cpuWritable = true});
}

@end
