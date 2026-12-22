//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

//
//  The SDF cross-frame cache: an SDF layer and a portal copy of its
//  elements share one retained field once their shape has rested, and a retained field equals a
//  freshly drawn one byte for byte.

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRPortalLayer.h"
#import "include/IPRSDFLayer.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace {

struct CopyScene {
    IPRLayer *root = nil;
    IPRSDFLayer *source = nil;
    IPRSDFLayer *copy = nil;
    IPRSDFElementLayer *element = nil;
};

IPRSDFKeyFillHighlightEffect *keyFillEffect() {
    IPRSDFKeyFillHighlightEffect *effect = [IPRSDFKeyFillHighlightEffect new];
    effect.keyHeight = 6;
    effect.fillHeight = 4;
    return effect;
}

CopyScene makeCopyScene() {
    CopyScene scene;
    scene.root = [IPRLayer new];
    scene.root.frame = CGRectMake(0, 0, 160, 120);
    scene.source = [IPRSDFLayer new];
    scene.source.frame = CGRectMake(0, 0, 160, 60);
    scene.source.effect = keyFillEffect();
    IPRLayer *container = [IPRLayer new];
    container.frame = CGRectMake(0, 0, 160, 60);
    scene.element = [IPRSDFElementLayer new];
    scene.element.frame = CGRectMake(30, 15, 100, 30);
    scene.element.cornerRadius = 15;
    [container addSublayer:scene.element];
    [scene.source addSublayer:container];
    scene.copy = [IPRSDFLayer new];
    scene.copy.frame = CGRectMake(0, 60, 160, 60);
    scene.copy.effect = keyFillEffect();
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(0, 0, 160, 60);
    portal.sourceLayer = container;
    [scene.copy addSublayer:portal];
    [scene.root addSublayer:scene.source];
    [scene.root addSublayer:scene.copy];
    return scene;
}

/// RGBA16Float pixels of `a` and `b` that differ, and the largest channel difference.
std::pair<size_t, float> halfFloatDifference(NSData *a, NSData *b) {
    if (a.length != b.length) {
        return {SIZE_MAX, INFINITY};
    }
    const auto *x = (const __fp16 *)a.bytes;
    const auto *y = (const __fp16 *)b.bytes;
    size_t pixels = 0;
    float largest = 0;
    for (size_t index = 0; index < a.length / 8; ++index) {
        bool differs = false;
        for (size_t channel = 0; channel < 4; ++channel) {
            const float difference = std::fabs((float)x[index * 4 + channel] - (float)y[index * 4 + channel]);
            differs |= difference > 0;
            largest = std::max(largest, difference);
        }
        pixels += differs ? 1 : 0;
    }
    return {pixels, largest};
}

/// Renders a frame for `time` and returns its bytes.
NSData *renderAt(IPRTestHarness *harness, double time) {
    [harness.renderer _setUpdateTime:time];
    return [[[harness render] readback] copy];
}

} // namespace

@interface IPRSDFCacheTests : XCTestCase
@end

@implementation IPRSDFCacheTests

/// The copies become eligible on the update whose four latest entries follow the change by more than
/// 0.25 s; the first eligible one draws and stores the field, and later frames reuse it for both
/// copies and draw no field. The frames equal those that draw the field every frame
/// (`IPR_SDF_INTERFRAME_CACHE=0`) byte for byte, also after an integral translation.
- (void)testPortalCopySharesTheRetainedFieldExactly {
    IPR_REQUIRE_METAL();
    CopyScene scene = makeCopyScene();
    IPRTestHarness *cached = [IPRTestHarness harnessWithLayer:scene.root renderScale:2];
    IPRTestHarness *fresh = [IPRTestHarness harnessWithLayer:scene.root renderScale:2];
    cached.output.pixelFormat = fresh.output.pixelFormat = MTLPixelFormatRGBA16Float;
    [cached.renderer _setRecordsFrameMetrics:YES];
    [fresh.renderer _setRecordsFrameMetrics:YES];
    [fresh.renderer _setSDFInterframeCacheEnabled:NO];
    for (int frame = 0; frame < 4; ++frame) {
        XCTAssertEqualObjects(
            renderAt(cached, frame * 0.5), renderAt(fresh, frame * 0.5), @"frame %d", frame
        );
        XCTAssertEqual(
            [cached.renderer _lastFrameMetrics].sdfCacheGroups, 0u, @"frame %d is not rested", frame
        );
    }
    XCTAssertEqualObjects(renderAt(cached, 2.0), renderAt(fresh, 2.0));
    auto metrics = [cached.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.sdfCacheGroups, 2u, @"source eligibility is shared by the copy");
    XCTAssertEqual(metrics.sdfCacheStores, 1u, @"the source draws and stores the field");
    XCTAssertEqual(metrics.sdfCacheHits, 1u, @"the copy reuses it in the same frame");
    XCTAssertGreaterThan(metrics.sdfCacheBytes, 0u);
    XCTAssertEqualObjects(renderAt(cached, 2.5), renderAt(fresh, 2.5));
    metrics = [cached.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.sdfCacheGroups, 2u, @"both copies are eligible");
    XCTAssertEqual(metrics.sdfCacheHits, 2u, @"a resting frame reuses the field for both copies");
    XCTAssertEqual(metrics.sdfFieldSurfaces, 0u, @"and draws none");
    const auto freshMetrics = [fresh.renderer _lastFrameMetrics];
    XCTAssertEqual(
        freshMetrics.sdfCacheStores, 1u, @"a new version every frame: the first copy draws the field again"
    );
    XCTAssertEqual(freshMetrics.sdfCacheHits, 1u, @"and the second reuses it within the frame");
    // Moving both layers by whole pixels is a translation: the field is reused at the new place.
    scene.source.position = CGPointMake(scene.source.position.x + 3, scene.source.position.y + 2.5);
    scene.copy.position = CGPointMake(scene.copy.position.x + 3, scene.copy.position.y + 2.5);
    for (int frame = 0; frame < 2; ++frame) {
        XCTAssertEqualObjects(
            renderAt(cached, 3.0 + frame * 0.5), renderAt(fresh, 3.0 + frame * 0.5), @"moved frame %d", frame
        );
        metrics = [cached.renderer _lastFrameMetrics];
        XCTAssertEqual(metrics.sdfCacheHits, 2u, @"moved frame %d reuses the field", frame);
        XCTAssertEqual(metrics.sdfFieldSurfaces, 0u, @"moved frame %d", frame);
    }
}

- (void)testIndependentGlassLayersShareOnlyMatchingFieldPixels {
    IPR_REQUIRE_METAL();
    CopyScene first = makeCopyScene();
    CopyScene second = makeCopyScene();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 320, 120);
    second.root.frame = CGRectMake(160, 0, 160, 120);
    [root addSublayer:first.root];
    [root addSublayer:second.root];

    IPRTestHarness *cached = [IPRTestHarness harnessWithLayer:root renderScale:2];
    IPRTestHarness *fresh = [IPRTestHarness harnessWithLayer:root renderScale:2];
    cached.output.pixelFormat = fresh.output.pixelFormat = MTLPixelFormatRGBA16Float;
    [cached.renderer _setRecordsFrameMetrics:YES];
    [fresh.renderer _setSDFInterframeCacheEnabled:NO];
    for (int frame = 0; frame < 5; ++frame) {
        XCTAssertEqualObjects(renderAt(cached, frame * 0.5), renderAt(fresh, frame * 0.5));
    }
    auto metrics = [cached.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.sdfCacheGroups, 4u);
    XCTAssertEqual(metrics.sdfFieldSurfaces, 1u);

    second.element.cornerRadius = 7;
    XCTAssertEqualObjects(renderAt(cached, 2.5), renderAt(fresh, 2.5));
    XCTAssertEqual([cached.renderer _lastFrameMetrics].sdfFieldSurfaces, 1u);
    XCTAssertEqualObjects(renderAt(cached, 3.0), renderAt(fresh, 3.0));
    XCTAssertEqual([cached.renderer _lastFrameMetrics].sdfFieldSurfaces, 0u);
}

/// Changing an element gives the source a new version: the retained field is dropped and drawn again;
/// the frames still equal the fresh ones.
- (void)testElementChangeDrawsTheFieldAgain {
    IPR_REQUIRE_METAL();
    CopyScene scene = makeCopyScene();
    IPRTestHarness *cached = [IPRTestHarness harnessWithLayer:scene.root renderScale:2];
    IPRTestHarness *fresh = [IPRTestHarness harnessWithLayer:scene.root renderScale:2];
    cached.output.pixelFormat = fresh.output.pixelFormat = MTLPixelFormatRGBA16Float;
    [cached.renderer _setRecordsFrameMetrics:YES];
    [fresh.renderer _setSDFInterframeCacheEnabled:NO];
    for (int frame = 0; frame < 6; ++frame) {
        XCTAssertEqualObjects(
            renderAt(cached, frame * 0.5), renderAt(fresh, frame * 0.5), @"frame %d", frame
        );
    }
    XCTAssertEqual([cached.renderer _lastFrameMetrics].sdfCacheHits, 2u);
    // An element moving inside the layer changes neither the bounds' size nor the transform: the
    // copies stay eligible and the new version draws the field again.
    scene.element.position = CGPointMake(scene.element.position.x + 4, scene.element.position.y);
    XCTAssertEqualObjects(renderAt(cached, 3.0), renderAt(fresh, 3.0));
    const auto metrics = [cached.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.sdfCacheStores, 1u, @"a new version is drawn and stored");
    XCTAssertEqual(metrics.sdfCacheHits, 1u, @"and reused by the copy");
}

/// The Output source and key-fill copy have different outer padding (100 and 1).
/// Copy version zero prevents its damage bounds from resetting the source's history.
- (void)testDifferentEffectPaddingStillRetainsTheField {
    IPR_REQUIRE_METAL();
    CopyScene scene = makeCopyScene();
    scene.source.effect = [IPRSDFOutputEffect new];
    // At scale one the 100-point padding fits the minimum retained-surface budget.
    IPRTestHarness *cached = [IPRTestHarness harnessWithLayer:scene.root renderScale:1];
    IPRTestHarness *fresh = [IPRTestHarness harnessWithLayer:scene.root renderScale:1];
    cached.output.pixelFormat = fresh.output.pixelFormat = MTLPixelFormatRGBA16Float;
    [cached.renderer _setRecordsFrameMetrics:YES];
    [fresh.renderer _setSDFInterframeCacheEnabled:NO];
    for (int frame = 0; frame < 6; ++frame) {
        XCTAssertEqualObjects(
            renderAt(cached, frame * 0.5), renderAt(fresh, frame * 0.5), @"frame %d", frame
        );
    }
    const auto metrics = [cached.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.sdfCacheGroups, 2u);
    XCTAssertEqual(metrics.sdfCacheHits, 2u);
    XCTAssertEqual(metrics.sdfFieldSurfaces, 0u);
}

/// One SDF layer alone has one copy and is never cached (below the duplicate minimum cache count).
- (void)testSingleCopyIsNeverCached {
    IPR_REQUIRE_METAL();
    CopyScene scene = makeCopyScene();
    [scene.copy removeFromSuperlayer];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:scene.root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    for (int frame = 0; frame < 8; ++frame) {
        renderAt(harness, frame * 0.5);
        XCTAssertEqual([harness.renderer _lastFrameMetrics].sdfCacheGroups, 0u, @"frame %d", frame);
    }
}

- (void)testCachedFramesAgainstUncachedFrames {
    IPR_REQUIRE_METAL();
    CopyScene scene = makeCopyScene();
    IPRTestHarness *cached = [IPRTestHarness harnessWithLayer:scene.root renderScale:2];
    IPRTestHarness *uncached = [IPRTestHarness harnessWithLayer:scene.root renderScale:2];
    cached.output.pixelFormat = uncached.output.pixelFormat = MTLPixelFormatRGBA16Float;
    [cached.renderer _setRecordsFrameMetrics:YES];
    [uncached.renderer _setRecordsFrameMetrics:YES];
    [uncached.renderer _setSDFCacheEnabled:NO];
    for (int frame = 0; frame < 6; ++frame) {
        NSData *a = renderAt(cached, frame * 0.5);
        NSData *b = renderAt(uncached, frame * 0.5);
        const auto [pixels, largest] = halfFloatDifference(a, b);
        if (frame < 4) {
            XCTAssertEqual(pixels, 0u, @"frame %d: largest difference %g", frame, largest);
        } else {
            NSLog(
                @"IPR_SDF_CACHE frame %d: %zu pixels differ from the uncached frame, largest %g",
                frame,
                pixels,
                largest
            );
        }
        XCTAssertEqual([uncached.renderer _lastFrameMetrics].sdfCacheGroups, 0u);
    }
    XCTAssertEqual([cached.renderer _lastFrameMetrics].sdfCacheHits, 2u);
}

@end
