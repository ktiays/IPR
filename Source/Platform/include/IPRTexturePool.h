//
//  Created by ktiays on 2026/2/2.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

NS_ASSUME_NONNULL_BEGIN

NS_SWIFT_NAME(TexturePool)
@interface IPRTexturePool : NSObject

/// Initialize using the default Metal device. Allocation returns nil if none is available.
- (instancetype)init;

/// Initialize texture pool with the specified Metal device.
/// @param device The Metal device used to create textures.
- (instancetype)initWithDevice:(id<MTLDevice>)device;

/// Acquire a texture from the pool.
/// If no suitable texture is available, a new one will be created.
/// @param width The width of the texture in pixels.
/// @param height The height of the texture in pixels.
/// @param pixelFormat The pixel format of the texture.
/// @param usage The intended usage of the texture.
/// @return A texture matching the specifications, or nil if creation failed.
- (id<MTLTexture> _Nullable)acquireTextureWithWidth:(NSUInteger)width
                                             height:(NSUInteger)height
                                        pixelFormat:(MTLPixelFormat)pixelFormat
                                              usage:(MTLTextureUsage)usage;

/// Release a texture back to the pool for reuse.
/// @param texture The texture to release. Must have been acquired from this pool.
- (void)releaseTexture:(id<MTLTexture>)texture;

/// Signal the end of the current frame.
/// This resets all textures to available state and cleans up idle textures.
- (void)endFrame;

/// Clear all cached textures from the pool.
- (void)purge;

/// The total number of textures currently in the pool.
@property (nonatomic, readonly) NSUInteger totalCachedTextures;

/// The total memory usage of all cached textures in bytes.
@property (nonatomic, readonly) NSUInteger totalMemoryUsage;

@end

NS_ASSUME_NONNULL_END
