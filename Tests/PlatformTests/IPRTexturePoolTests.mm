//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <XCTest/XCTest.h>
#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRTexturePool.h"
#include "Metal/TexturePool.h"
#include "Metal/RenderContext.h"
#import "include/IPRRenderContext.h"

@interface IPRTexturePoolTests : XCTestCase
@end

@implementation IPRTexturePoolTests

- (void)testCommonPoolSharesNativeCheckoutAndPersistentOwnership {
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    ipr::metal::TexturePool pool(device);
    const ipr::TextureDescriptor descriptor{ipr::PixelFormat::RGBA16Unorm,
        ipr::TextureUsage::ShaderRead | ipr::TextureUsage::RenderTarget};
    id<MTLTexture> first = pool.acquireTexture(17, 11, descriptor);
    XCTAssertNotNil(first);
    XCTAssertEqual(first.width, 64u);
    XCTAssertEqual(first.height, 64u);
    auto second = pool.acquireTexture(17, 11, MTLPixelFormatRGBA16Unorm,
        MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget);
    XCTAssertNotEqual(first, second);
    pool.releaseTexture(first);
    auto reused = pool.acquireTexture(17, 11, MTLPixelFormatRGBA16Unorm,
        MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget);
    XCTAssertEqual(first, reused);
    XCTAssertTrue(pool.removeTextureForPersistentUse(first));
    pool.endFrame();
    auto next = pool.acquireTexture(17, 11, descriptor);
    XCTAssertNotEqual(next, first);
    XCTAssertFalse(pool.removeTextureForPersistentUse(first));
    pool.purge();
    XCTAssertEqual(pool.totalCachedTextures(), 0u);
    XCTAssertEqual(first.width, 64u);
    XCTAssertNil(pool.acquireTexture(0, 11, descriptor));
    XCTAssertNil(pool.acquireTexture(17, 11, {}));
}

- (void)testCommonContextAllocatesSupportedFormats {
    IPR_REQUIRE_METAL();
    ipr::metal::RenderContext context;
    context.device = MTLCreateSystemDefaultDevice();
    const ipr::PixelFormat formats[] = {ipr::PixelFormat::BGRA8Unorm, ipr::PixelFormat::R16Unorm,
        ipr::PixelFormat::R32Float, ipr::PixelFormat::RGBA16Unorm, ipr::PixelFormat::RGBA16Float,
        ipr::PixelFormat::RGBA32Float};
    const MTLPixelFormat nativeFormats[] = {MTLPixelFormatBGRA8Unorm, MTLPixelFormatR16Unorm,
        MTLPixelFormatR32Float, MTLPixelFormatRGBA16Unorm, MTLPixelFormatRGBA16Float, MTLPixelFormatRGBA32Float};
    for (size_t index = 0; index < 6; ++index) {
        id<MTLTexture> texture = context.acquireTemporaryTexture(17, 11, {formats[index], ipr::TextureUsage::ShaderRead});
        XCTAssertNotNil(texture);
        XCTAssertEqual(texture.width, 17u);
        XCTAssertEqual(texture.height, 11u);
        XCTAssertEqual(texture.pixelFormat, nativeFormats[index]);
        XCTAssertEqual(texture.usage, MTLTextureUsageShaderRead);
    }
    XCTAssertNil(context.acquireTemporaryTexture(0, 11, {ipr::PixelFormat::BGRA8Unorm}));
    XCTAssertNil(context.acquireTemporaryTexture(17, 11, {}));
}

- (void)testCppContextCopiesResourcesButKeepsIndependentPassGeometry {
    IPR_REQUIRE_METAL();
    ipr::metal::RenderContext original;
    original.device = MTLCreateSystemDefaultDevice();
    original.commandQueue = [original.device newCommandQueue];
    original.currentCommandBuffer = [original.commandQueue commandBuffer];
    original.targetSize = {0.1, 0.2};
    original.renderScale = 3;
    original.drawablePixelSize = {1, 2};
    original.texturePool = std::make_shared<ipr::metal::TexturePool>(original.device);
    original.frameMetrics = std::make_shared<ipr::FrameMetrics>();
    ipr::metal::RenderContext copy = original;
    XCTAssertEqual(copy.device, original.device);
    XCTAssertEqual(copy.currentCommandBuffer, original.currentCommandBuffer);
    XCTAssertTrue(copy.texturePool == original.texturePool);
    XCTAssertTrue(copy.frameMetrics == original.frameMetrics);
    XCTAssertEqual(copy.drawablePixelSize.width, 1);
    XCTAssertEqual(copy.drawablePixelSize.height, 2);
    copy.mapping = ipr::rendering::ContextMapping::translation({7, 8});
    copy.setClipBounds(CGRectMake(1, 2, 3, 4));
    copy.opacity = 0.25;
    XCTAssertTrue(original.mapping == ipr::rendering::ContextMapping{});
    XCTAssertTrue(CGRectIsInfinite(original.clipBounds()));
    XCTAssertEqual(original.opacity, 1);
    std::weak_ptr<ipr::metal::TexturePool> pool = original.texturePool;
    original.texturePool.reset();
    XCTAssertFalse(pool.expired());
    copy.texturePool.reset();
    XCTAssertTrue(pool.expired());
}

- (void)testCppContextRoundTripsClipBounds {
    ipr::metal::RenderContext context;
    const CGRect bounds[] = {
        CGRectInfinite, CGRectNull, CGRectZero,
        CGRectMake(7.5, -3.25, 9.125, 10.75),
        CGRectMake(7, 8, -3, -4),
    };
    for (CGRect value : bounds) {
        context.setClipBounds(value);
        CGRect restored = context.clipBounds();
        XCTAssertEqual(restored.origin.x, value.origin.x);
        XCTAssertEqual(restored.origin.y, value.origin.y);
        XCTAssertEqual(restored.size.width, value.size.width);
        XCTAssertEqual(restored.size.height, value.size.height);
    }
}

- (void)testCppContextUnpooledAllocationAndBridgeDefaults {
    IPR_REQUIRE_METAL();
    ipr::metal::RenderContext context;
    context.device = MTLCreateSystemDefaultDevice();
    id<MTLTexture> texture = context.acquireTemporaryTexture(19, 11, MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead);
    XCTAssertNotNil(texture);
    XCTAssertEqual(texture.width, 19u);
    XCTAssertEqual(texture.height, 11u);
    XCTAssertNil(context.acquireTemporaryTexture(0, 11, MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead));
    IPRRenderContext *bridge = [IPRRenderContext new];
    IPRRenderContext *copy = [bridge copy];
    XCTAssertEqual(copy.renderScale, 1);
    XCTAssertEqual(copy.opacity, 1);
    XCTAssertTrue(CGSizeEqualToSize(copy.size, CGSizeZero));
    XCTAssertTrue(CGSizeEqualToSize(copy.drawableSize, CGSizeZero));
    XCTAssertNil(copy.device);
}

// Pooled surfaces round to the tiered allocation grid (64 up to 512, 128 up to 2048, 256 beyond).
- (void)testCppPoolRoundsToTheAllocationGridAndChecksOutExclusively {
    IPR_REQUIRE_METAL();
    ipr::metal::TexturePool pool(MTLCreateSystemDefaultDevice());
    const std::pair<size_t, size_t> sizes[] = {
        {1, 64}, {64, 64}, {65, 128}, {256, 256}, {257, 320}, {1025, 1152}, {1206, 1280}, {2049, 2304},
    };
    for (const auto &[requested, expected] : sizes) {
        id<MTLTexture> first = pool.acquireTexture(requested, 1, MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead);
        XCTAssertNotNil(first);
        XCTAssertEqual(first.width, expected);
        XCTAssertEqual(first.height, 64u);
        id<MTLTexture> second = pool.acquireTexture(requested, 1, MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead);
        XCTAssertNotEqual(first, second);
        pool.releaseTexture(first);
        XCTAssertEqual(pool.acquireTexture(requested, 1, MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead), first);
        pool.purge();
    }
}

- (void)testCppPoolRetirementAndPersistentOwnership {
    IPR_REQUIRE_METAL();
    ipr::metal::TexturePool pool(MTLCreateSystemDefaultDevice());
    auto metrics = std::make_shared<ipr::FrameMetrics>();
    pool.setFrameMetrics(metrics);
    XCTAssertNil(pool.acquireTexture(0, 1, MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead));
    XCTAssertEqual(metrics->poolAcquisitions, 0u);
    id<MTLTexture> cached = pool.acquireTexture(32, 32, MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead);
    XCTAssertTrue(pool.removeTextureForPersistentUse(cached));
    XCTAssertFalse(pool.removeTextureForPersistentUse(cached));
    XCTAssertEqual(pool.residentBytes(), 0u);
    pool.endFrame();
    id<MTLTexture> transient = pool.acquireTexture(32, 32, MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead);
    XCTAssertNotEqual(cached, transient);
    // Used in this frame only, the transient texture survives the free lifetime's first three
    // collects and is released by the fourth; the persistent one is no longer the pool's.
    for (int frame = 0; frame < 3; ++frame) {
        pool.endFrame();
    }
    XCTAssertEqual(pool.totalCachedTextures(), 1u);
    pool.endFrame();
    XCTAssertEqual(pool.totalCachedTextures(), 0u);
    XCTAssertEqual(metrics->poolAllocations, 2u);
    XCTAssertEqual(cached.width, 64u);
}

// A texture taken out for persistent use returns to the pool as a free entry: resident again, and
// the next request of its class reuses it without an allocation.
- (void)testCppPoolTakesBackAPersistentTexture {
    IPR_REQUIRE_METAL();
    ipr::metal::TexturePool pool(MTLCreateSystemDefaultDevice());
    auto metrics = std::make_shared<ipr::FrameMetrics>();
    pool.setFrameMetrics(metrics);
    id<MTLTexture> kept = pool.acquireTexture(64, 64, MTLPixelFormatRGBA16Unorm, MTLTextureUsageShaderRead);
    const uint64_t bytes = pool.residentBytes();
    XCTAssertTrue(pool.removeTextureForPersistentUse(kept));
    pool.endFrame();
    XCTAssertEqual(pool.residentBytes(), 0u);
    XCTAssertTrue(pool.returnTextureFromPersistentUse(kept));
    XCTAssertFalse(pool.returnTextureFromPersistentUse(kept));
    XCTAssertFalse(pool.returnTextureFromPersistentUse(nil));
    XCTAssertEqual(pool.residentBytes(), bytes);
    XCTAssertEqual(pool.inUseBytes(), 0u);
    XCTAssertEqual(pool.acquireTexture(64, 64, MTLPixelFormatRGBA16Unorm, MTLTextureUsageShaderRead), kept);
    XCTAssertEqual(metrics->poolAllocations, 1u);
    XCTAssertEqual(metrics->poolHits, 1u);
}

- (void)testDefaultBridgeInitializationRemainsUsable {
    IPR_REQUIRE_METAL();
    IPRTexturePool *pool = [IPRTexturePool new];
    XCTAssertNotNil([pool acquireTextureWithWidth:32 height:32 pixelFormat:MTLPixelFormatBGRA8Unorm usage:MTLTextureUsageShaderRead]);
    [pool endFrame];
    [pool purge];
}

- (void)testPoolTexturesArePrivateAndBridgeTexturesStayHostWritable {
    IPR_REQUIRE_METAL();
    ipr::metal::RenderContext context;
    context.device = MTLCreateSystemDefaultDevice();
    context.texturePool = std::make_shared<ipr::metal::TexturePool>(context.device);
    id<MTLTexture> gpuOnly = context.acquireTemporaryTexture(40, 40, MTLPixelFormatRGBA16Unorm, MTLTextureUsageShaderRead);
    XCTAssertEqual(gpuOnly.storageMode, MTLStorageModePrivate);
    XCTAssertTrue(gpuOnly.usage & MTLTextureUsageRenderTarget, @"GPU-only usage folds to render target plus shader read");
    // A render-target request of the same size reuses the read-only texture once released.
    context.releaseTemporaryTexture(gpuOnly);
    XCTAssertEqual(context.acquireTemporaryTexture(40, 40, MTLPixelFormatRGBA16Unorm, MTLTextureUsageRenderTarget), gpuOnly);
    id<MTLTexture> writable = context.acquireTemporaryTexture(40, 40, MTLPixelFormatRGBA16Unorm, MTLTextureUsageShaderRead, {.cpuWritable = true});
    XCTAssertNotEqual(writable.storageMode, MTLStorageModePrivate);
    XCTAssertNotEqual(writable, gpuOnly);
    id<MTLTexture> mip = context.acquireMipmappedTexture(40, 40, MTLPixelFormatRGBA16Unorm, MTLTextureUsageShaderRead);
    XCTAssertEqual(mip.width, 40u, @"mipmapped textures are exact-size");
    XCTAssertGreaterThan(mip.mipmapLevelCount, 1u);
    id<MTLTexture> staging = context.acquireStagingTexture(40, 40, MTLPixelFormatBGRA8Unorm);
    XCTAssertNotEqual(staging.storageMode, MTLStorageModePrivate);
    XCTAssertEqual(context.texturePool->totalCachedTextures(), 3u, @"staging textures are not pooled");
}

- (void)testBudgetBoundsIdlePoolAndReportsOverrun {
    IPR_REQUIRE_METAL();
    ipr::metal::TexturePool pool(MTLCreateSystemDefaultDevice());
    auto metrics = std::make_shared<ipr::FrameMetrics>();
    pool.setFrameMetrics(metrics);
    const uint64_t one = [pool.acquireTexture(64, 64, MTLPixelFormatRGBA16Unorm, MTLTextureUsageShaderRead) allocatedSize];
    pool.setByteBudget(2 * one);
    std::vector<id<MTLTexture>> held;
    for (int i = 0; i < 3; ++i) {
        held.push_back(pool.acquireTexture(64, 64, MTLPixelFormatRGBA16Unorm, MTLTextureUsageShaderRead));
    }
    XCTAssertEqual(pool.residentBytes(), 4 * one, @"checked-out textures are never evicted");
    XCTAssertEqual(pool.budgetOverrunBytes(), 2 * one);
    auto cleanup = pool.endFrame();
    XCTAssertEqual(cleanup.evictedTextures, 0u, @"the frame's working set is kept");
    XCTAssertEqual(pool.workingSetBytes(), 4 * one);
    held.clear();
    // Unused textures are released after the free lifetime of four frames, whatever the budget.
    for (int frame = 0; frame < 2; ++frame) {
        XCTAssertEqual(pool.endFrame().evictedTextures, 0u);
    }
    cleanup = pool.endFrame();
    XCTAssertEqual(cleanup.evictedTextures, 4u);
    XCTAssertEqual(pool.residentBytes(), 0u);
    // Within the lifetime the budget still bounds the idle pool: two frames that used different
    // textures leave more resident than either frame's working set, and the excess goes least
    // recently used first.
    pool.setByteBudget(one);
    held.push_back(pool.acquireTexture(64, 64, MTLPixelFormatRGBA16Unorm, MTLTextureUsageShaderRead));
    held.push_back(pool.acquireTexture(64, 64, MTLPixelFormatRGBA16Unorm, MTLTextureUsageShaderRead));
    held.clear();
    pool.endFrame();
    const uint64_t evictionsBefore = metrics->poolEvictions;
    held.push_back(pool.acquireTexture(128, 128, MTLPixelFormatRGBA16Unorm, MTLTextureUsageShaderRead));
    held.push_back(pool.acquireTexture(128, 128, MTLPixelFormatRGBA16Unorm, MTLTextureUsageShaderRead));
    const uint64_t large = [held.front() allocatedSize];
    held.clear();
    cleanup = pool.endFrame();
    XCTAssertEqual(cleanup.evictedTextures, 2u, @"the earlier frame's textures exceed the working set");
    XCTAssertEqual(metrics->poolEvictions - evictionsBefore, 2u);
    XCTAssertEqual(pool.residentBytes(), 2 * large);
}

@end
