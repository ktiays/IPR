//
//  Created by ktiays on 2025/10/29.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>
#include <CoreGraphics/CoreGraphics.h>
#import <Metal/Metal.h>

#import "IPRTextureDescriptor.h"
#import "IPRLayerRenderContent.h"

NS_ASSUME_NONNULL_BEGIN

/// Per-pass rendering state handed to contents and filters.
///
/// Coordinate contract: `size` is the logical size (points) of the current render target's valid
/// region. `drawableSize` is the integral pixel size the renderer allocated for that region; a texture
/// obtained from the pool may be larger, so shaders normalise by the texture's actual dimensions and
/// treat only the top-left `drawableSize` pixels as valid.
NS_SWIFT_NAME(RenderContext)
@interface IPRRenderContext : NSObject

/// Logical size (points) of the current render target's valid region.
@property (nonatomic, assign, readonly) CGSize size;

/// Points-to-pixels scale.
@property (nonatomic, assign, readonly) CGFloat renderScale;

/// Integral pixel size of the current render target's valid region.
@property (nonatomic, assign, readonly) CGSize drawableSize;

/// Opacity applied to contents drawn directly into the current target.
@property (nonatomic, assign, readonly) CGFloat opacity;

@property (nonatomic, readonly) id<MTLDevice> device;

@property (nonatomic, readonly, nullable) id<MTLCommandQueue> commandQueue;

/// The frame's command buffer. Inside a content's or filter's callback every pass the renderer
/// made before the call is already encoded into it, and what the renderer or a built-in filter
/// (`-[IPRBuiltInFilter applyWithInputs:context:]`) encodes during the call is encoded when it is
/// asked for, so passes the callback encodes here keep the order in which it encodes them.
@property (nonatomic, readonly, nullable) id<MTLCommandBuffer> currentCommandBuffer;

/// The render command encoder of the pass this context has open, or nil. The renderer ends its own
/// passes before it calls a content or filter, so the property is nil when a callback is entered;
/// it is non-nil only for a pass that work done on this context during the callback left open, such
/// as a built-in filter applied through it. Outside such a callback, while the renderer records a
/// frame's passes for later encoding, an open pass has no encoder yet and the property is nil.
@property (nonatomic, readonly, nullable) id<MTLRenderCommandEncoder> currentRenderCommandEncoder;

/// A shared full-screen triangle-strip quad (4 x `IPRFullScreenVertex`) for filter passes.
@property (nonatomic, readonly, nullable) id<MTLBuffer> fullScreenQuadBuffer;

- (id<MTLTexture> _Nullable)acquireDrawableSizeTextureWithDescriptor:(IPRTextureDescriptor *)descriptor;

/// Acquire a temporary texture from the texture pool. The pool may return a larger texture.
/// The texture is automatically returned to the pool at the end of the frame. Textures acquired
/// through this interface keep host access (shared or managed storage) so a content provider can
/// upload with `replaceRegion:`; the renderer's own intermediates use private storage.
- (id<MTLTexture> _Nullable)acquireTemporaryTextureWithWidth:(NSUInteger)width
                                                      height:(NSUInteger)height
                                                 pixelFormat:(MTLPixelFormat)pixelFormat
                                                       usage:(MTLTextureUsage)usage;

@end

NS_ASSUME_NONNULL_END
