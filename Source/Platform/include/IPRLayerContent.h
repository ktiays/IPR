//
//  Created by ktiays on 2026/1/29.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>
#include <CoreGraphics/CoreGraphics.h>
#import <Metal/Metal.h>

#import "IPRLayerRenderContent.h"

@class IPRRenderContext;

NS_ASSUME_NONNULL_BEGIN

/// Posted (with the content as `object`) whenever a content's texels or size change.
/// Built-in contents post it; external implementations must post it after any mutation.
FOUNDATION_EXPORT NSNotificationName const IPRLayerContentDidChangeNotification;

/// A provider of a layer's texels.
///
/// Sizing contract: `contentSizeForRenderScale:` returns the content's *logical size multiplied by
/// `renderScale`* in pixels. It may be fractional and must be scale-invariant in logical terms
/// (`size(s) / s` is the same for every `s`). Storage uses `rasterSizeForRenderScale:` when supplied,
/// otherwise this same size. The renderer allocates its ceiling as an integer slot; every texel
/// must be initialised. Display mapping is independent of this storage resolution.
NS_SWIFT_NAME(LayerContent)
@protocol IPRLayerContent <NSObject>

/// Logical size x renderScale, in pixels (fractional allowed), or a size with a non-positive
/// dimension when there is nothing to draw.
- (CGSize)contentSizeForRenderScale:(CGFloat)renderScale;

/// Writes the content into `texture` at the integer slot `atlasRect` (pixels). Every texel of the slot
/// must be initialised. Returns NO when the content could not be produced; the renderer then leaves
/// the content undrawn and retries on the next explicitly requested frame.
- (BOOL)renderContentToTexture:(id<MTLTexture>)texture atlasRect:(CGRect)atlasRect inContext:(IPRRenderContext *)context;

@optional

/// Actual source texel extent, independent of logical placement. Defaults to
/// `contentSizeForRenderScale:`. Images return their native pixel dimensions at every scale.
- (CGSize)rasterSizeForRenderScale:(CGFloat)renderScale;

/// Returns a standalone (typically mipmapped) texture to draw instead of the atlas slot when the
/// content is drawn at `targetPixelSize` pixels, or nil to use the atlas. Implement for contents
/// that need prefiltering under heavy minification.
- (nullable id<MTLTexture>)standaloneTextureForTargetPixelSize:(CGSize)targetPixelSize inContext:(IPRRenderContext *)context;

/// YES to store this *color* content in an RGBA16Unorm atlas instead of BGRA8Unorm.
/// This is a storage-precision hint only; it never changes how the texels are interpreted.
/// Defaults to NO if not implemented.
@property (nonatomic, readonly) BOOL requiresHighPrecisionTexture;

@end

NS_ASSUME_NONNULL_END
