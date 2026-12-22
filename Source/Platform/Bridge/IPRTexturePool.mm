//
//  Created by ktiays on 2026/2/2.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "Bridge/IPRTexturePool+Private.h"
#include "Metal/TexturePool.h"

@implementation IPRTexturePool {
    std::unique_ptr<ipr::metal::TexturePool> _cppPool;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _cppPool = std::make_unique<ipr::metal::TexturePool>(MTLCreateSystemDefaultDevice());
    }
    return self;
}

- (instancetype)initWithDevice:(id<MTLDevice>)device {
    self = [super init];
    if (self) {
        _cppPool = std::make_unique<ipr::metal::TexturePool>(device);
    }
    return self;
}

- (id<MTLTexture>)acquireTextureWithWidth:(NSUInteger)width
                                 height:(NSUInteger)height
                            pixelFormat:(MTLPixelFormat)pixelFormat
                                  usage:(MTLTextureUsage)usage {
    return _cppPool->acquireTexture(width, height, pixelFormat, usage);
}

- (void)releaseTexture:(id<MTLTexture>)texture {
    _cppPool->releaseTexture(texture);
}

- (BOOL)_removeTextureForPersistentUse:(id<MTLTexture>)texture {
    return _cppPool->removeTextureForPersistentUse(texture);
}

- (void)endFrame {
    _cppPool->endFrame();
}

- (void)purge {
    _cppPool->purge();
}

- (NSUInteger)totalCachedTextures {
    return _cppPool->totalCachedTextures();
}

- (NSUInteger)totalMemoryUsage {
    return _cppPool->totalMemoryUsage();
}

@end
