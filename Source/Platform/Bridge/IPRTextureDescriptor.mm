//
//  Created by ktiays on 2026/1/25.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRTextureDescriptor.h"
#include <TargetConditionals.h>

@implementation IPRTextureDescriptor {
    MTLPixelFormat _pixelFormat;
    MTLTextureUsage _usage;
    MTLStorageMode _storageMode;
}

+ (instancetype)textureDescriptorWithPixelFormat:(MTLPixelFormat)format {
    return [[self alloc] initWithPixelFormat:format];
}

- (instancetype)initWithPixelFormat:(MTLPixelFormat)format {
    self = [super init];
    if (self) {
        _pixelFormat = format;
        _usage = MTLTextureUsageShaderRead;
        #if TARGET_OS_IPHONE
        _storageMode = MTLStorageModeShared;
        #else
        _storageMode = MTLStorageModeManaged;
        #endif
    }
    return self;
}

- (MTLPixelFormat)pixelFormat {
    return _pixelFormat;
}

- (void)setPixelFormat:(MTLPixelFormat)format {
    _pixelFormat = format;
}

- (MTLTextureUsage)usage {
    return _usage;
}

- (void)setUsage:(MTLTextureUsage)usage {
    _usage = usage;
}

- (MTLStorageMode)storageMode {
    return _storageMode;
}

- (void)setStorageMode:(MTLStorageMode)mode {
    _storageMode = mode;
}

@end
