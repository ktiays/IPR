//
//  Created by ktiays on 2026/1/25.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Metal/Metal.h>

NS_ASSUME_NONNULL_BEGIN

NS_SWIFT_NAME(TextureDescriptor)
@interface IPRTextureDescriptor : NSObject

/// The size and bit layout of all pixels in the texture.
@property (nonatomic, assign) MTLPixelFormat pixelFormat;

/// Options that determine how you can use the texture.
@property (nonatomic, assign) MTLTextureUsage usage;

/// The location and access permissions of the texture.
///
/// In iOS and tvOS, the default value is `MTLStorageMode.shared`.
/// In macOS, the default value is `MTLStorageMode.managed`.
@property (nonatomic, assign) MTLStorageMode storageMode;

+ (instancetype)textureDescriptorWithPixelFormat:(MTLPixelFormat)pixelFormat;

- (instancetype)initWithPixelFormat:(MTLPixelFormat)pixelFormat NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;

@end

NS_ASSUME_NONNULL_END
