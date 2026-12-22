//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#include "Metal/LayerRenderer.h"
#import "include/IPRAlphaThresholdFilter.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRVariableBlurFilter.h"
#import "include/IPRPortalLayer.h"
#import "include/IPRLayerOutput.h"
#import "include/IPRLayerOutputContent.h"
#import "include/IPRBackdropLayer.h"
#import "Bridge/IPRTexturePool+Private.h"
#import "include/IPRSDFLayer.h"

static IPRLayer *cacheSolid(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

@interface IPRRasterCacheTests : XCTestCase
@end

@implementation IPRRasterCacheTests

- (void)testCachedPortalInstancesKeepTheirOwnSourceHiding {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 160, 100);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(4, 4, 48, 48);
    group.opacity = 0.5;
    IPRLayer *source = cacheSolid(CGRectMake(0, 0, 32, 32), IPRRed);
    [group addSublayer:source];
    [group addSublayer:cacheSolid(CGRectMake(20, 20, 28, 28), IPRBlue)];
    [root addSublayer:group];
    IPRPortalLayer *reader = [IPRPortalLayer new];
    reader.frame = CGRectMake(60, 4, 32, 32);
    reader.sourceLayer = source;
    [root addSublayer:reader];
    IPRPortalLayer *replay = [IPRPortalLayer new];
    replay.frame = CGRectMake(100, 4, 48, 48);
    replay.sourceLayer = group;
    // Both instances of the group draw through its surface: the replay takes the group's opacity.
    replay.matchesOpacity = YES;
    [root addSublayer:replay];
    IPRTestHarness *cached = [IPRTestHarness harnessWithLayer:root renderScale:2];
    IPRTestHarness *reference = [IPRTestHarness harnessWithLayer:root renderScale:2];
    cached.output.pixelFormat = reference.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
    [cached.renderer _setRecordsFrameMetrics:YES];
    [reference.renderer _setRasterCacheEnabled:NO];
    for (int state = 0; state < 4; ++state) {
        reader.hidesSourceLayer = state != 0 && state != 3;
        reader.hidesSourceLayerInOtherPortals = state == 2;
        for (int frame = 0; frame < 4; ++frame) {
            [cached render];
            [reference render];
            XCTAssertEqualObjects(
                [cached.output readback], [reference.output readback], @"state %d frame %d", state, frame
            );
        }
        const auto metrics = [cached.renderer _lastFrameMetrics];
        if (state == 1) {
            // The layer-keyed cache alternates between two different instance hiding signatures.
            XCTAssertEqual(metrics.rasterCacheHits, 0u);
            XCTAssertGreaterThan(metrics.rasterCacheMissRouting, 0u);
        } else {
            XCTAssertGreaterThan(metrics.rasterCacheHits, 0u, @"state %d", state);
        }
    }
}

- (void)testSourceHidingChangeIsClassifiedAsRoutingMiss {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 112, 64);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(4, 4, 48, 48);
    group.opacity = 0.5;
    IPRLayer *source = cacheSolid(CGRectMake(0, 0, 32, 32), IPRRed);
    [group addSublayer:source];
    [group addSublayer:cacheSolid(CGRectMake(20, 20, 28, 28), IPRBlue)];
    [root addSublayer:group];
    IPRPortalLayer *reader = [IPRPortalLayer new];
    reader.frame = CGRectMake(64, 4, 32, 32);
    reader.sourceLayer = source;
    [root addSublayer:reader];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    for (int frame = 0; frame < 3; ++frame) {
        [harness render];
    }
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u);
    reader.hidesSourceLayer = YES;
    [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.rasterCacheMissRouting, 1u, @"instance hiding changes only the routing signature");
    XCTAssertEqual(metrics.rasterCacheMissRevision, 0u, @"the group's model revision is unchanged");
    NSData *cached = [[harness.output readback] copy];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness render];
    XCTAssertEqualObjects(cached, [harness.output readback]);
}

- (void)testClosedOutputDependencyInvalidatesAndPublishesForOutsideReader {
    IPR_REQUIRE_METAL();
    // LayerOutput is renderer-owned, so the reference needs an independent scene and output.
    NSMutableArray<IPRLayer *> *roots = [NSMutableArray array];
    NSMutableArray<IPRLayer *> *sources = [NSMutableArray array];
    NSMutableArray<IPRLayerOutput *> *outputs = [NSMutableArray array];
    NSMutableArray<IPRTestHarness *> *harnesses = [NSMutableArray array];
    for (int variant = 0; variant < 2; ++variant) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 128, 96);
        IPRLayer *group = [IPRLayer new];
        group.frame = CGRectMake(4, 4, 64, 48);
        group.opacity = 0.5;
        IPRLayer *source = cacheSolid(CGRectMake(0, 0, 24, 24), IPRRed);
        [group addSublayer:source];
        IPRLayerOutput *output = [[IPRLayerOutput alloc] initWithSourceLayer:source
                                                                  updateMode:IPRLayerOutputUpdateModeLive];
        IPRLayer *consumer = [IPRLayer new];
        consumer.frame = CGRectMake(32, 0, 24, 24);
        consumer.content = [[IPRLayerOutputContent alloc] initWithOutput:output];
        [group addSublayer:consumer];
        [root addSublayer:group];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
        harness.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
        [harness.renderer _setRecordsFrameMetrics:YES];
        [harness.renderer _setRasterCacheEnabled:variant == 0];
        [roots addObject:root];
        [sources addObject:source];
        [outputs addObject:output];
        [harnesses addObject:harness];
    }
    for (int state = 0; state < 3; ++state) {
        for (int variant = 0; variant < 2; ++variant) {
            if (state == 1) {
                ((IPRSolidColorContent *)sources[variant].content).color = IPRBlue;
                [[NSNotificationCenter defaultCenter]
                    postNotificationName:IPRLayerContentDidChangeNotification
                                  object:sources[variant].content];
            } else if (state == 2) {
                IPRLayer *outside = [IPRLayer new];
                outside.frame = CGRectMake(88, 4, 24, 24);
                outside.content = [[IPRLayerOutputContent alloc] initWithOutput:outputs[variant]];
                [roots[variant] addSublayer:outside];
            }
        }
        for (int frame = 0; frame < 4; ++frame) {
            [harnesses[0] render];
            [harnesses[1] render];
            XCTAssertEqualObjects(
                [harnesses[0].output readback],
                [harnesses[1].output readback],
                @"state %d frame %d",
                state,
                frame
            );
        }
        if (state < 2) {
            XCTAssertGreaterThan([harnesses[0].renderer _lastFrameMetrics].rasterCacheHits, 0u);
        }
    }
}

- (void)testPoolTransferSurvivesEndFrameWithoutBeingReissued {
    IPR_REQUIRE_METAL();
    IPRTexturePool *pool = [[IPRTexturePool alloc] initWithDevice:MTLCreateSystemDefaultDevice()];
    const auto usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    id<MTLTexture> retained = [pool acquireTextureWithWidth:32 height:32 pixelFormat:MTLPixelFormatRGBA16Unorm usage:usage];
    XCTAssertTrue([pool _removeTextureForPersistentUse:retained]);
    XCTAssertFalse([pool _removeTextureForPersistentUse:retained]);
    [pool endFrame];
    id<MTLTexture> next = [pool acquireTextureWithWidth:32 height:32 pixelFormat:MTLPixelFormatRGBA16Unorm usage:usage];
    XCTAssertNotEqual(retained, next);
}

- (void)testStaticBlurAndOpacityReuseMatchUncachedPixelsAfterMutations {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 128);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(16, 16, 64, 64);
    IPRLayer *child = cacheSolid(CGRectMake(0, 0, 40, 40), IPRRed);
    [group addSublayer:child];
    [group addSublayer:cacheSolid(CGRectMake(24, 24, 40, 40), IPRBlue)];
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 2;
    group.filters = @[blur];
    [root addSublayer:group];
    IPRLayer *sibling = cacheSolid(CGRectMake(100, 100, 16, 16), IPRGreen);
    [root addSublayer:sibling];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    [harness render];
    XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].rasterCacheBytes, 0u);
    sibling.opacity = 0.5;
    [harness render];
    auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.rasterCacheHits, 1u);
    XCTAssertEqual(metrics.filterApplications, 0u);
    XCTAssertEqual(metrics.offscreenGroups, 0u);
    group.opacity = 0.5;
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u);

    for (int mutation = 0; mutation < 5; ++mutation) {
        if (mutation == 0) {
            child.position = CGPointMake(24, 20);
        } else if (mutation == 1) {
            blur.radius = 4;
        } else if (mutation == 2) {
            group.position = CGPointMake(48.25, 48.5);
        } else if (mutation == 3) {
            ((IPRSolidColorContent *)child.content).color = IPRGreen;
            [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:child.content];
        } else {
            harness.renderer.renderScale = 2;
        }
        [harness render];
        XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 0u);
        [harness render];
        [harness render];
        XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u);
        NSData *cached = [[harness.output readback] copy];
        [harness.renderer _setRasterCacheEnabled:NO];
        [harness render];
        XCTAssertEqualObjects(cached, [harness.output readback]);
        [harness.renderer _setRasterCacheEnabled:YES];
        [harness render];
    }
}

- (void)testCustomFiltersAndFailedContentsAreNotFrozen {
    IPR_REQUIRE_METAL();
    IPRLayer *root = cacheSolid(CGRectMake(0, 0, 32, 32), IPRRed);
    IPRIdentityFilter *custom = [IPRIdentityFilter new];
    root.filters = @[custom];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    [harness render];
    XCTAssertEqual(custom.applyCount, 2u);
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 0u);

    IPRLayer *child = cacheSolid(CGRectMake(0, 0, 16, 16), IPRBlue);
    [root addSublayer:child];
    root.filters = @[];
    root.opacity = 0.5;
    IPRSolidColorContent *content = (IPRSolidColorContent *)child.content;
    content.failRendering = YES;
    [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:content];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheBytes, 0u);
    content.failRendering = NO;
    [harness render];
    IPRAssertPixel(harness.output, 8, 8, simd_make_float4(0, 0, 0.5, 0.5), 0.01f);
    [harness render];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u);
}

- (void)testProjectionReusesOnlyItsPreprojectionRaster {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 128);
    IPRLayer *group = cacheSolid(CGRectMake(32, 32, 48, 48), IPRRed);
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 3;
    group.filters = @[blur];
    group.transform = CATransform3DMakeRotation(0.1, 0, 0, 1);
    [root addSublayer:group];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    [harness render];
    group.transform = CATransform3DMakeRotation(0.4, 0, 0, 1);
    [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.rasterCacheHits, 1u);
    XCTAssertEqual(metrics.filterApplications, 0u);
    XCTAssertEqual(metrics.projectionPasses, 1u);
    NSData *cached = [[harness.output readback] copy];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness render];
    XCTAssertEqualObjects(cached, [harness.output readback]);
}

/// Under an axis-aligned scale a group is rasterized in its layer's space, so its raster does not
/// follow an animating scale: the cached raster is composited as one stretched quad, without a
/// filter application, an offscreen group or a projection pass.
- (void)testScaledGroupReusesItsLocalRasterAcrossScales {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 128);
    IPRLayer *group = cacheSolid(CGRectMake(32, 32, 48, 48), IPRRed);
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 3;
    group.filters = @[blur];
    group.transform = CATransform3DMakeScale(1.1, 1.05, 1);
    [root addSublayer:group];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    [harness render];
    group.transform = CATransform3DMakeScale(1.3, 1.2, 1);
    [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.rasterCacheHits, 1u);
    XCTAssertEqual(metrics.filterApplications, 0u);
    XCTAssertEqual(metrics.offscreenGroups, 0u);
    XCTAssertEqual(metrics.projectionPasses, 0u);
    // The stretched quad covers the scaled group: the blurred edge's midpoint lies at the scaled
    // half width, 48 * 1.3 / 2 = 31.2 points from the center (pixel 174.4 at scale 2).
    IPRAssertPixel(harness.output, 112, 112, IPRRed, .02);
    IPRAssertPixel(harness.output, 174, 112, simd_make_float4(.5, 0, 0, .5), .08);
    NSData *cached = [[harness.output readback] copy];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].projectionPasses, 0u);
    XCTAssertEqualObjects(cached, [harness.output readback]);
}

- (void)testCompositionReuseTracksRoutingChangesButNotOpacityValues {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    root.opacity = 0.5;
    [root addSublayer:cacheSolid(CGRectMake(0, 0, 32, 32), IPRRed)];
    [root addSublayer:cacheSolid(CGRectMake(16, 16, 32, 32), IPRBlue)];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].sceneCompositionBuilds, 1u);
    root.opacity = 0.25;
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].sceneCompositionBuilds, 0u);
    root.opacity = 1;
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].sceneCompositionBuilds, 1u);
    [root addSublayer:cacheSolid(CGRectMake(0, 0, 8, 8), IPRGreen)];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].sceneCompositionBuilds, 1u);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].sceneCompositionBuilds, 0u);
}

- (void)testBudgetEvictionPreservesPixels {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    // The root shows the whole groups, so each keeps its whole 1024 px raster rather than a window;
    // its sublayers draw over all of it (a group's raster holds what its sublayers draw).
    root.frame = CGRectMake(0, 0, 1024, 1024);
    IPRSolidColorContent *shared = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(8, 8) color:IPRRed];
    // More group rasters than the 32 MiB budget holds in the 4-byte intermediate format of the
    // harness's BGRA8 output: the cache admits some and evicts the rest.
    constexpr NSUInteger kGroups = 10;
    for (NSUInteger i = 0; i < kGroups; ++i) {
        IPRLayer *group = [IPRLayer new];
        group.frame = CGRectMake(0, 0, 1024, 1024);
        group.opacity = 0.5;
        for (int j = 0; j < 2; ++j) {
            IPRLayer *child = [IPRLayer new];
            child.frame = CGRectMake(0, 0, 1024, 1024);
            child.content = shared;
            [group addSublayer:child];
        }
        [root addSublayer:group];
    }
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    [harness render];
    XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].rasterCacheBytes, 0u);
    XCTAssertLessThanOrEqual([harness.renderer _lastFrameMetrics].rasterCacheBytes, 32u * 1024u * 1024u);
    [harness render];
    auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertGreaterThan(metrics.rasterCacheHits, 0u);
    XCTAssertLessThan(metrics.rasterCacheHits, kGroups);
    NSData *cached = [[harness.output readback] copy];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness render];
    XCTAssertEqualObjects(cached, [harness.output readback]);
}

- (void)testRemovedCachedLayerReleasesWithoutAtlasChanges {
    IPR_REQUIRE_METAL();
    IPRLayer *root = cacheSolid(CGRectMake(0, 0, 32, 32), IPRRed);
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    __weak IPRLayer *removed = nil;
    @autoreleasepool {
        IPRLayer *group = [IPRLayer new];
        group.frame = root.frame;
        group.opacity = 0.5;
        for (int i = 0; i < 2; ++i) {
            IPRLayer *child = [IPRLayer new];
            child.frame = root.frame;
            child.content = root.content;
            [group addSublayer:child];
        }
        [root addSublayer:group];
        [harness render];
        [harness render];
        [harness render];
        XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u);
        removed = group;
        [group removeFromSuperlayer];
        [harness render];
        XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 0u);
        XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheBytes, 0u);
    }
    XCTAssertNil(removed);
}

- (void)testFailedSlotRetryDoesNotServeStaleAncestorRaster {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 64);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(8, 8, 48, 48);
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 2;
    group.filters = @[blur];
    IPRLayer *child = cacheSolid(CGRectMake(0, 0, 48, 48), IPRRed);
    [group addSublayer:child];
    [root addSublayer:group];
    IPRLayer *sibling = cacheSolid(CGRectMake(72, 8, 16, 16), IPRGreen);
    [root addSublayer:sibling];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    [harness render];
    sibling.opacity = 0.5;
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u, @"the blurred group is cached");
    IPRAssertPixel(harness.output, 32, 32, IPRRed, .02);
    // The child's content changes but fails to render: the group must not show the old raster.
    IPRSolidColorContent *content = (IPRSolidColorContent *)child.content;
    content.color = IPRBlue;
    content.failRendering = YES;
    [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:content];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 0u);
    XCTAssertLessThan([harness.output pixelAtX:32 y:32].w, .02f, @"a failed content draws nothing");
    // The retry happens on the next requested frame and produces the new pixels.
    content.failRendering = NO;
    [root setNeedsRedraw];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 1u);
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 0u);
    IPRAssertPixel(harness.output, 32, 32, IPRBlue, .02);
    [harness render];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u, @"the recovered group is cached again");
    IPRAssertPixel(harness.output, 32, 32, IPRBlue, .02);
}

- (void)testUnrelatedAtlasSlotUpdateKeepsStableGroupCached {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 64);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(8, 8, 48, 48);
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 2;
    group.filters = @[blur];
    [group addSublayer:cacheSolid(CGRectMake(0, 0, 48, 48), IPRRed)];
    [root addSublayer:group];
    // A sibling whose content changes every frame lives in the same atlas as the group's child.
    IPRLayer *animated = cacheSolid(CGRectMake(72, 8, 16, 16), IPRGreen);
    [root addSublayer:animated];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    [harness render];
    XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].rasterCacheBytes, 0u);
    IPRSolidColorContent *content = (IPRSolidColorContent *)animated.content;
    for (int frame = 0; frame < 4; ++frame) {
        content.color = simd_make_float4(0, 1, 0.2f * frame, 1);
        [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:content];
        [harness render];
        auto metrics = [harness.renderer _lastFrameMetrics];
        XCTAssertEqual(metrics.atlasRasterAttempts, 1u, @"frame %d re-rasterizes only the animated slot", frame);
        XCTAssertEqual(metrics.rasterCacheHits, 1u, @"frame %d keeps the stable group cached", frame);
        IPRAssertPixel(harness.output, 32, 32, IPRRed, .02);
        IPRAssertPixel(harness.output, 80, 16, simd_make_float4(0, 1, 0.2f * frame, 1), .02);
    }
    NSData *cached = [[harness.output readback] copy];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness render];
    XCTAssertEqualObjects(cached, [harness.output readback], @"cached and uncached pixels match");
}

/// A budget too small for one frame forces eviction at every frame end; the pixels must not
/// depend on which textures happened to survive.
- (void)testTinyPoolBudgetKeepsPixelsIdentical {
    IPR_REQUIRE_METAL();
    IPRLayer *root = cacheSolid(CGRectMake(0, 0, 128, 96), IPRWhite);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(8, 8, 64, 64);
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 3;
    group.filters = @[blur];
    [group addSublayer:cacheSolid(CGRectMake(4, 4, 40, 40), IPRRed)];
    [root addSublayer:group];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(60, 20, 48, 48);
    IPRBlurFilter *backdropBlur = [IPRBlurFilter new];
    backdropBlur.radius = 2;
    backdrop.filters = @[backdropBlur];
    [root addSublayer:backdrop];
    IPRLayer *projected = cacheSolid(CGRectMake(70, 60, 30, 20), IPRBlue);
    projected.transform = CATransform3DMakeRotation(0.3, 0, 0, 1);
    [root addSublayer:projected];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness render];
    NSData *reference = [[harness.output readback] copy];
    [harness.renderer _setTexturePoolBudget:1];
    for (int frame = 0; frame < 3; ++frame) {
        // Move the group (which changes several rasters) and return it: the returned frame must
        // match the reference although textures were evicted and re-allocated in between.
        group.position = CGPointMake(40 + frame, 40);
        [harness render];
        const auto metrics = [harness.renderer _lastFrameMetrics];
        XCTAssertEqual(metrics.poolBudgetBytes, 1u);
        XCTAssertLessThanOrEqual(metrics.poolIdleBytes, std::max<uint64_t>(metrics.poolWorkingSetBytes, metrics.poolPeakInUseBytes),
            @"frame %d keeps no more than its working set", frame);
        XCTAssertGreaterThan(metrics.poolBudgetOverrunBytes, 0u);
        group.position = CGPointMake(40, 40);
        [harness render];
        XCTAssertEqualObjects(reference, [harness.output readback], @"frame %d", frame);
    }
    [harness.renderer _setTexturePoolBudget:0];
    [harness render];
    XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].poolBudgetBytes, 1u, @"budget 0 restores the automatic budget");
}

/// A group that grows for 200 frames must not grow the pool: after the budget applies the idle
/// pool stays within it, allocations settle, and evicted textures are released once their
/// submissions complete.
- (void)testGrowingGroupDoesNotGrowThePool {
    IPR_REQUIRE_METAL();
    IPRLayer *root = cacheSolid(CGRectMake(0, 0, 640, 480), IPRWhite);
    IPRBackdropLayer *glass = [IPRBackdropLayer new];
    glass.frame = CGRectMake(20, 20, 64, 64);
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 4;
    glass.filters = @[blur];
    [root addSublayer:glass];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    uint64_t budget = 0;
    uint64_t lateAllocations = 0;
    for (int frame = 0; frame < 200; ++frame) {
        const double t = frame / 199.0;
        glass.frame = CGRectMake(20, 20, 64 + 336 * t, 64 + 236 * t);
        [harness render];
        const auto metrics = [harness.renderer _lastFrameMetrics];
        budget = metrics.poolBudgetBytes;
        XCTAssertGreaterThan(budget, 0u);
        XCTAssertLessThanOrEqual(metrics.poolIdleBytes, std::max<uint64_t>(budget, std::max(metrics.poolWorkingSetBytes, metrics.poolPeakInUseBytes)),
            @"frame %d idle pool over budget and working set", frame);
        if (frame >= 100) {
            lateAllocations += metrics.poolAllocations;
        }
    }
    XCTAssertLessThanOrEqual(lateAllocations, 200u, @"at most two fresh allocations per frame once the size sweep is under way");
    // At rest the working-set window expires and the idle pool shrinks to the budget.
    [glass removeFromSuperlayer];
    for (int frame = 0; frame < 6; ++frame) {
        [harness render];
    }
    XCTAssertLessThanOrEqual([harness.renderer _lastFrameMetrics].poolIdleBytes, budget);
    [harness.renderer _cppRenderer].waitForOutstandingFrames();
    [harness.renderer _cppRenderer].processCompletedFrames();
    XCTAssertEqual([harness.renderer _retiredInFlightBytes], 0u);
}

// A moved group keeps its raster: its pixels depend on its extent and subpixel phase, not on where
// it is. A whole-pixel move replays it without filtering; a move that changes the phase renders
// again; the frame always equals an uncached render. (A blur reads the target's grid, which
// `testWholePixelMovesKeepAVariableBlurOnTheTargetsGrid` covers: the filter here is an alpha threshold.)
- (void)testWholePixelMovesReuseTheRaster {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 96);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(16.25, 12, 48, 40);
    [group addSublayer:cacheSolid(CGRectMake(0, 0, 30, 30), IPRRed)];
    [group addSublayer:cacheSolid(CGRectMake(18, 10, 30, 30), IPRBlue)];
    IPRAlphaThresholdFilter *threshold = [IPRAlphaThresholdFilter new];
    threshold.amount = 0.5;
    group.filters = @[threshold];
    [root addSublayer:group];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    harness.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
    [harness.renderer _setRecordsFrameMetrics:YES];
    const auto matchesUncached = [&]() {
        NSData *cached = [[harness.output readback] copy];
        [harness.renderer _setRasterCacheEnabled:NO];
        [harness render];
        NSData *uncached = [[harness.output readback] copy];
        [harness.renderer _setRasterCacheEnabled:YES];
        [harness render];
        return [cached isEqualToData:uncached];
    };
    for (int frame = 0; frame < 3; ++frame) {
        [harness render];
    }
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u);

    // 3.5 and -2 points at scale 2: whole pixels.
    group.position = CGPointMake(group.position.x + 3.5, group.position.y - 2);
    [harness render];
    auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.rasterCacheHits, 1u, @"a whole-pixel move replays the raster");
    XCTAssertEqual(metrics.filterApplications, 0u);
    XCTAssertTrue(matchesUncached());

    // A quarter point at scale 2 is half a pixel: another phase.
    group.position = CGPointMake(group.position.x + 0.25, group.position.y);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 0u, @"a subpixel move renders again");
    XCTAssertTrue(matchesUncached());
    [harness render];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u);

    // An anchor change moves the layer too: by whole pixels here, 12 points.
    group.anchorPoint = CGPointMake(0.25, 0.5);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u, @"an anchor change keeps the raster");
    XCTAssertTrue(matchesUncached());

    // A bounds change is new content.
    group.bounds = CGRectMake(0, 0, 50, 40);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 0u);
    XCTAssertTrue(matchesUncached());
}

// A variable blur's chain is aligned on the target's pixel grid (`VariableBlurFilter`), so its output
// depends on where the layer lies on it modulo the coarsest level, not only on its subpixel phase: a
// raster holding one, its own or a sublayer's, moved by whole pixels that are no multiple of that
// level equals a fresh render at the new position.
- (void)testWholePixelMovesKeepAVariableBlurOnTheTargetsGrid {
    IPR_REQUIRE_METAL();
    for (int sublayer = 0; sublayer < 2; ++sublayer) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 160, 96);
        IPRLayer *group = [IPRLayer new];
        group.frame = CGRectMake(16, 12, 64, 48);
        IPRLayer *blurred = group;
        if (sublayer) {
            blurred = [IPRLayer new];
            blurred.frame = group.bounds;
            [group addSublayer:blurred];
            IPRBlurFilter *blur = [IPRBlurFilter new];
            blur.radius = 1;
            group.filters = @[ blur ];
        }
        [blurred addSublayer:cacheSolid(CGRectMake(0, 0, 30, 30), IPRRed)];
        [blurred addSublayer:cacheSolid(CGRectMake(18, 10, 30, 30), IPRBlue)];
        IPRVariableBlurFilter *variableBlur = [IPRVariableBlurFilter new];
        variableBlur.radius = 6;
        // A constant opaque mask: without one the variable blur draws nothing.
        IPRLayer *mask = cacheSolid(blurred.bounds, IPRWhite);
        mask.compositesInParent = NO;
        [blurred addSublayer:mask];
        variableBlur.mask = mask;
        blurred.filters = @[ variableBlur ];
        [root addSublayer:group];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
        harness.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
        [harness.renderer _setRecordsFrameMetrics:YES];
        for (int frame = 0; frame < 3; ++frame) {
            [harness render];
        }
        XCTAssertGreaterThan(
            [harness.renderer _lastFrameMetrics].rasterCacheHits, 0u, @"sublayer %d", sublayer
        );

        // 1.5 points at scale 2: three pixels, no multiple of the chain's alignment.
        group.position = CGPointMake(group.position.x + 1.5, group.position.y + 1.5);
        [harness render];
        NSData *moved = [[harness.output readback] copy];
        IPRTestHarness *fresh = [IPRTestHarness harnessWithLayer:root renderScale:2];
        fresh.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
        [fresh render];
        XCTAssertEqualObjects(moved, [fresh.output readback], @"sublayer %d", sublayer);
    }
}

@end
