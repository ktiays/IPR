//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRGlassForegroundFilter.h"
#import "include/IPRLayerOutputContent.h"
#import "include/IPRMultiplyColorFilter.h"
#import "include/IPROpacityPairFilter.h"
#import "include/IPRPortalLayer.h"
#import "include/IPRSDFLayer.h"
#import "include/IPRVibrantColorMatrixFilter.h"
#import <XCTest/XCTest.h>

static IPRLayer *solidPortalTestLayer(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

/// Gives a portal whose anchor point is (0, 0) the bounds that put its replay's top left at its own,
/// since replay is centered on the portal's bounds size times its anchor point.
static void alignReplayToOrigin(IPRLayer *portal) {
    const CGSize size = portal.bounds.size;
    portal.bounds = CGRectMake(-size.width / 2, -size.height / 2, size.width, size.height);
}

@interface IPRPortalTests : XCTestCase
@end
@implementation IPRPortalTests
- (void)testDetachedSourceReplaysAtEachPortalAndUpdates {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 32);
    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(200, 100, 24, 24);
    IPRSolidColorContent *color = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(24, 24) color:simd_make_float4(1, 0, 0, 1)];
    source.content = color;
    for (CGFloat x : {4.0, 52.0}) {
        IPRPortalLayer *portal = [IPRPortalLayer new];
        portal.frame = CGRectMake(x, 4, 24, 24);
        portal.sourceLayer = source;
        [root addSublayer:portal];
    }
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness render];
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:12 y:12].r, 1, .01);
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:60 y:12].r, 1, .01);
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:40 y:12].a, 0, .01);
    color.color = simd_make_float4(0, 1, 0, 1);
    [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:color];
    [harness render];
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:12 y:12].g, 1, .01);
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:60 y:12].g, 1, .01);
}
- (void)testBackdropReplaysAtDestinationInsteadOfCopyingSourcePixels {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 32);
    for (int index = 0; index < 2; ++index) {
        IPRLayer *background = [IPRLayer new];
        background.frame = CGRectMake(index * 48, 0, 48, 32);
        background.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(48, 32)
            color:index ? simd_make_float4(0, 1, 0, 1) : simd_make_float4(1, 0, 0, 1)];
        [root addSublayer:background];
    }
    IPRBackdropLayer *source = [IPRBackdropLayer new];
    source.frame = CGRectMake(4, 4, 24, 24);
    IPRMultiplyColorFilter *multiply = [IPRMultiplyColorFilter new];
    multiply.color = IPRColorMake(.5, .5, .5, 1);
    source.filters = @[multiply];
    [root addSublayer:source];
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(52, 4, 24, 24);
    portal.sourceLayer = source;
    [root addSublayer:portal];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness render];
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:12 y:12].r, .5, .01);
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:60 y:12].g, .5, .01);
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:60 y:12].r, 0, .01);
}

- (void)testNestedPortalIgnoresSourceRootTransformAndOpacityButPreservesClip {
    IPR_REQUIRE_METAL();
    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(200, 100, 24, 24);
    source.transform = CATransform3DMakeScale(3, 3, 1);
    source.opacity = .5;
    source.clipToBounds = YES;
    IPRLayer *child = [IPRLayer new];
    child.frame = CGRectMake(12, 0, 24, 24);
    child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(24, 24) color:IPRRed];
    [source addSublayer:child];
    IPRPortalLayer *inner = [IPRPortalLayer new];
    inner.frame = CGRectMake(200, 100, 24, 24);
    inner.sourceLayer = source;
    IPRPortalLayer *outer = [IPRPortalLayer new];
    outer.frame = CGRectMake(4, 4, 24, 24);
    outer.sourceLayer = inner;
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 48, 32);
    [root addSublayer:outer];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [h render];
    // Without matchesOpacity the replay is opaque: the source's own opacity does not reach it.
    IPRAssertPixel(h.output, 20, 12, IPRRed, .01);
    IPRAssertPixel(h.output, 32, 12, IPRClear, .01);
    IPRAssertPixel(h.output, 8, 12, IPRClear, .01);
}
- (void)testTransformedPortalCompositesEveryReplayedChild {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 64);
    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(0, 0, 32, 32);
    for (int index = 0; index < 2; ++index) {
        IPRLayer *child = [IPRLayer new];
        child.frame = CGRectMake(index * 16, 0, 16, 32);
        child.content = [[IPRSolidColorContent alloc] initWithPixelSize:child.bounds.size color:index ? IPRGreen : IPRRed];
        [source addSublayer:child];
    }
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.anchorPoint = CGPointZero;
    portal.frame = CGRectMake(16, 16, 32, 32);
    alignReplayToOrigin(portal);
    portal.transform = CATransform3DMakeScale(2, .5, 1);
    portal.sourceLayer = source;
    [root addSublayer:portal];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [h render];
    IPRAssertPixel(h.output, 24, 20, IPRRed, .01);
    IPRAssertPixel(h.output, 64, 20, IPRGreen, .01);
    IPRAssertPixel(h.output, 64, 40, IPRClear, .01);
}

- (void)testTransformedBackdropPortalCapturesDestinationInPainterOrder {
    IPR_REQUIRE_METAL();
    for (NSNumber *scale in @[@1, @2]) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 128, 64);
        root.content = [[IPRQuadrantContent alloc] initWithPixelSize:root.bounds.size
            topLeft:IPRRed topRight:IPRGreen bottomLeft:IPRRed bottomRight:IPRGreen];
        IPRBackdropLayer *source = [IPRBackdropLayer new];
        source.frame = CGRectMake(200, 100, 32, 32);
        IPRMultiplyColorFilter *multiply = [IPRMultiplyColorFilter new];
        multiply.color = IPRColorMake(.5, .5, .5, 1);
        source.filters = @[multiply];
        IPRPortalLayer *portal = [IPRPortalLayer new];
        portal.anchorPoint = CGPointZero;
        portal.frame = CGRectMake(48, 16, 32, 32);
        alignReplayToOrigin(portal);
        portal.transform = CATransform3DMakeScale(2, .5, 1);
        portal.sourceLayer = source;
        [root addSublayer:portal];
        IPRLayer *cover = [IPRLayer new];
        cover.frame = CGRectMake(80, 16, 8, 16);
        cover.content = [[IPRSolidColorContent alloc] initWithPixelSize:cover.bounds.size color:IPRBlue];
        [root addSublayer:cover];
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:scale.doubleValue];
        const NSUInteger factor = scale.unsignedIntegerValue;
        for (int frame = 0; frame < 3; ++frame) {
            [h render];
            IPRAssertPixel(h.output, 56 * factor, 24 * factor, simd_make_float4(.5, 0, 0, 1), .01);
            IPRAssertPixel(h.output, 72 * factor, 24 * factor, simd_make_float4(0, .5, 0, 1), .01);
            IPRAssertPixel(h.output, 84 * factor, 24 * factor, IPRBlue, .01);
            IPRAssertPixel(h.output, 100 * factor, 24 * factor, simd_make_float4(0, .5, 0, 1), .01);
            IPRAssertPixel(h.output, 100 * factor, 40 * factor, IPRGreen, .01);
        }
        portal.transform = CATransform3DMakeScale(.5, 1, 1);
        [h render];
        IPRAssertPixel(h.output, 56 * factor, 24 * factor, simd_make_float4(.5, 0, 0, 1), .01);
        IPRAssertPixel(h.output, 72 * factor, 24 * factor, IPRGreen, .01);
    }
}

- (void)testTransformedGlassPortalPreservesDispersionAndMarginWidths {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 160, 128);
    root.content = [[IPRQuadrantContent alloc] initWithPixelSize:root.bounds.size
        topLeft:simd_make_float4(0, 0, 0, 1) topRight:IPRWhite bottomLeft:simd_make_float4(0, 0, 0, 1) bottomRight:IPRWhite];
    IPRBackdropLayer *source = [IPRBackdropLayer new];
    source.frame = CGRectMake(0, 0, 64, 128);
    IPRSDFLayer *shape = [IPRSDFLayer new];
    shape.frame = source.bounds;
    shape.effect = [IPRSDFOutputEffect new];
    [shape addSublayer:IPRMakeSDFElement(CGRectMake(8, 8, 48, 112), 0, IPRCornerCurveCircular)];
    shape.compositesInParent = NO;
    [source addSublayer:shape];
    IPRGlassForegroundFilter *glass = [IPRGlassForegroundFilter new];
    glass.shape = shape;
    glass.refractionAmount = 0;
    glass.aberrationHeight = 0;
    glass.edgeEnd = 0;
    glass.edgeOpacityStart = 1;
    glass.edgeOpacityEnd = 0;
    // The 64 x 128 point source surface halves the horizontal dispersion.
    glass.aberrationAmount = 18;
    glass.aberrationAngle = M_PI_2;
    glass.aberrationOffset = 40;
    glass.edgeStart = -28;
    IPRIdentityFilter *capture = [IPRIdentityFilter new];
    source.filters = @[capture, glass];
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.anchorPoint = CGPointZero;
    portal.frame = CGRectMake(16, 16, 64, 128);
    alignReplayToOrigin(portal);
    portal.transform = CATransform3DMakeScale(2, .5, 1);
    portal.sourceLayer = source;
    [root addSublayer:portal];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [h render];
    // The capture covers the source's bounds; the foreground's dispersion does not widen it.
    XCTAssertEqualWithAccuracy(CGRectGetWidth(capture.capturedInput.frame), 64, 1e-9);
    const simd_float4 dispersed = [h.output pixelAtX:144 y:96];
    XCTAssertGreaterThan(dispersed.z, dispersed.y + .02);
    XCTAssertGreaterThan(dispersed.y, dispersed.x + .005);
    glass.aberrationAmount = 0;
    [h render];
    const simd_float4 neutral = [h.output pixelAtX:144 y:96];
    XCTAssertEqualWithAccuracy(neutral.x, neutral.z, .003);
}

- (void)testTransformedPortalRetainsIsolationFiltersAndGroupedOpacity {
    IPR_REQUIRE_METAL();
    for (BOOL isolated : {NO, YES}) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 96, 64);
        root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size color:IPRRed];
        IPRLayer *source = [IPRLayer new];
        source.frame = CGRectMake(0, 0, 32, 32);
        if (isolated) {
            source.content = [[IPRSolidColorContent alloc] initWithPixelSize:source.bounds.size color:IPRGreen];
        }
        IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
        backdrop.frame = source.bounds;
        IPRMultiplyColorFilter *half = [IPRMultiplyColorFilter new];
        half.color = IPRColorMake(.5, .5, .5, 1);
        backdrop.filters = @[half];
        [source addSublayer:backdrop];
        IPRPortalLayer *portal = [IPRPortalLayer new];
        portal.anchorPoint = CGPointZero;
        portal.frame = CGRectMake(16, 16, 32, 32);
        alignReplayToOrigin(portal);
        portal.sourceLayer = source;
        portal.transform = CATransform3DMakeScale(2, .5, 1);
        portal.opacity = .5;
        portal.filters = @[half];
        portal.isolatesCompositing = isolated;
        [root addSublayer:portal];
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
        [h render];
        IPRAssertPixel(h.output, 32, 24, isolated ? simd_make_float4(.5, .125, 0, 1) : simd_make_float4(.625, 0, 0, 1), .01);
        IPRAssertPixel(h.output, 32, 40, IPRRed, .01);
    }
}

- (void)testTransformedBackdropPortalInsideClippedGroupUsesEnclosingCaptureOffset {
    IPR_REQUIRE_METAL();
    for (CATransform3D transform : {CATransform3DMakeScale(2, .5, 1), CATransform3DMakeScale(-2, .5, 1), CATransform3DMakeRotation(M_PI_2, 0, 0, 1)}) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 128, 80);
        root.content = [[IPRQuadrantContent alloc] initWithPixelSize:root.bounds.size
            topLeft:IPRRed topRight:IPRGreen bottomLeft:IPRRed bottomRight:IPRGreen];
        IPRBackdropLayer *source = [IPRBackdropLayer new];
        source.frame = CGRectMake(0, 0, 32, 32);
        IPRMultiplyColorFilter *half = [IPRMultiplyColorFilter new];
        half.color = IPRColorMake(.5, .5, .5, 1);
        source.filters = @[half];
        IPRLayer *group = [IPRLayer new];
        group.frame = CGRectMake(40, 8, 48, 48);
        group.clipToBounds = YES;
        group.opacity = .5;
        group.filters = @[[IPRIdentityFilter new]];
        IPRPortalLayer *portal = [IPRPortalLayer new];
        portal.frame = CGRectMake(16, 16, 32, 32);
        portal.sourceLayer = source;
        portal.transform = transform;
        [group addSublayer:portal];
        [root addSublayer:group];
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
        h.output.textureUsage = MTLTextureUsageRenderTarget;
        [h render];
        IPRAssertPixel(h.output, 72, 40, simd_make_float4(0, .75, 0, 1), .01);
        IPRAssertPixel(h.output, 92, 40, IPRGreen, .01);
        IPRAssertPixel(h.output, 32, 40, IPRRed, .01);
        portal.transform = CATransform3DMakeScale(0, 1, 1);
        [h render];
        IPRAssertPixel(h.output, 72, 40, IPRGreen, .01);
    }
}

- (void)testDetachedSourceIsReleasedAfterFrameAndClearsPortal {
    IPR_REQUIRE_METAL();
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(0, 0, 24, 24);
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:portal renderScale:1];
    @autoreleasepool {
        IPRLayer *source = [IPRLayer new];
        source.frame = portal.frame;
        source.content = [[IPRSolidColorContent alloc] initWithPixelSize:source.bounds.size color:IPRRed];
        portal.sourceLayer = source;
        [h render];
        IPRAssertPixel(h.output, 12, 12, IPRRed, .01);
    }
    XCTAssertNil(portal.sourceLayer);
    NSUInteger frames = h.output.frameCount;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(h.output.frameCount, frames + 1);
    IPRAssertPixel(h.output, 12, 12, IPRClear, .01);
}
- (void)testRecursivePortalsLeaveIndependentContentVisible {
    IPR_REQUIRE_METAL();
    for (BOOL indirect : {NO, YES}) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 64, 32);
        IPRPortalLayer *a = [IPRPortalLayer new];
        a.frame = CGRectMake(0, 0, 24, 24);
        IPRPortalLayer *b = [IPRPortalLayer new];
        b.frame = a.frame;
        a.sourceLayer = indirect ? b : a;
        b.sourceLayer = a;
        [root addSublayer:a];
        IPRLayer *valid = [IPRLayer new];
        valid.frame = CGRectMake(32, 0, 24, 24);
        valid.content = [[IPRSolidColorContent alloc] initWithPixelSize:valid.bounds.size color:IPRGreen];
        [root addSublayer:valid];
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
        [h render];
        IPRAssertPixel(h.output, 40, 12, IPRGreen, .01);
        auto pixel = [h.output pixelAtX:8 y:12];
        XCTAssertEqualWithAccuracy(pixel.g, 0, .01);
        XCTAssertEqualWithAccuracy(pixel.r, pixel.b, .01);
        XCTAssertEqualWithAccuracy(pixel.a, 1, .01);
    }
}

- (void)testProjectedBackdropSiblingsCaptureEarlierSiblingResults {
    IPR_REQUIRE_METAL();
    for (NSNumber *renderScale in @[@1, @2]) {
        for (NSNumber *scale in @[@1, @1.000001, @1.3]) {
            IPRLayer *root = [IPRLayer new];
            root.frame = CGRectMake(0, 0, 128, 64);
            root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size color:IPRWhite];
            IPRLayer *source = [IPRLayer new];
            source.frame = CGRectMake(0, 0, 48, 32);
            IPRBackdropLayer *first = nil;
            for (int index = 0; index < 2; ++index) {
                IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
                backdrop.frame = source.bounds;
                IPRMultiplyColorFilter *filter = [IPRMultiplyColorFilter new];
                filter.color = IPRColorMake(.5, .5, .5, 1);
                backdrop.filters = @[filter];
                [source addSublayer:backdrop];
                if (index == 0) {
                    first = backdrop;
                }
            }
            IPRPortalLayer *portal = [IPRPortalLayer new];
            portal.frame = CGRectMake(32, 16, 48, 32);
            portal.sourceLayer = source;
            portal.transform = CATransform3DMakeScale(scale.doubleValue, 1, 1);
            [root addSublayer:portal];
            IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:renderScale.doubleValue];
            const NSUInteger factor = renderScale.unsignedIntegerValue;
            [h render];
            IPRAssertPixel(h.output, 56 * factor, 32 * factor, simd_make_float4(.25, .25, .25, 1), .01);
            IPRAssertPixel(h.output, 4 * factor, 4 * factor, IPRWhite, .01);
            first.opacity = .5;
            [h render];
            IPRAssertPixel(h.output, 56 * factor, 32 * factor, simd_make_float4(.375, .375, .375, 1), .01);
        }
    }
}

// A translucent or filtered replay uses an offscreen group. Its backdrop must
// sample the preceding local fill, not replace it with the destination below
// the group.
- (void)testOffscreenPortalBackdropIncludesEarlierLocalFill {
    IPR_REQUIRE_METAL();
    for (NSNumber *renderScale in @[ @1, @2 ]) {
        for (NSNumber *scale in @[ @1, @1.2 ]) {
            for (NSNumber *filtered in @[ @NO, @YES ]) {
                IPRLayer *root = [IPRLayer new];
                root.frame = CGRectMake(0, 0, 128, 64);
                root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size
                                                                         color:IPRBlue];
                IPRLayer *source = [IPRLayer new];
                source.frame = CGRectMake(0, 0, 48, 32);
                IPRLayer *fill = [IPRLayer new];
                fill.frame = source.bounds;
                fill.content = [[IPRSolidColorContent alloc] initWithPixelSize:fill.bounds.size color:IPRRed];
                [source addSublayer:fill];
                IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
                backdrop.frame = source.bounds;
                [source addSublayer:backdrop];
                IPRPortalLayer *portal = [IPRPortalLayer new];
                portal.frame = CGRectMake(32, 16, 48, 32);
                portal.sourceLayer = source;
                portal.transform = CATransform3DMakeScale(scale.doubleValue, 1, 1);
                portal.opacity = .5;
                if (filtered.boolValue) {
                    IPROpacityPairFilter *pair = [IPROpacityPairFilter new];
                    pair.amount = .5;
                    portal.filters = @[ pair ];
                }
                [root addSublayer:portal];
                IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root
                                                         renderScale:renderScale.doubleValue];
                const NSUInteger factor = renderScale.unsignedIntegerValue;
                [h render];
                IPRAssertPixel(h.output, 56 * factor, 32 * factor, simd_make_float4(.5, 0, .5, 1), .01);
                IPRAssertPixel(h.output, 4 * factor, 4 * factor, IPRBlue, .01);
                fill.content = [[IPRSolidColorContent alloc] initWithPixelSize:fill.bounds.size
                                                                         color:IPRGreen];
                [h render];
                IPRAssertPixel(h.output, 56 * factor, 32 * factor, simd_make_float4(0, .5, .5, 1), .01);
            }
        }
    }
}

// Ordinary offscreen ancestors must preserve preceding children just like portal replay.
// Otherwise a falling lens can replace the track with the ancestor's older backdrop.
- (void)testOffscreenGroupBackdropIncludesEarlierLocalFill {
    IPR_REQUIRE_METAL();
    for (NSNumber *renderScale in @[ @1, @2 ]) {
        for (NSNumber *rounded in @[ @NO, @YES ]) {
            IPRLayer *root = solidPortalTestLayer(CGRectMake(0, 0, 128, 64), IPRBlue);
            IPRLayer *group = [IPRLayer new];
            group.frame = CGRectMake(32, 16, 64, 32);
            group.opacity = .5;
            if (rounded.boolValue) {
                group.clipToBounds = YES;
                group.cornerRadius = 8;
            }
            IPRLayer *fill = solidPortalTestLayer(CGRectMake(0, 0, 32, 32), IPRRed);
            [group addSublayer:fill];
            IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
            backdrop.frame = group.bounds;
            [group addSublayer:backdrop];
            [root addSublayer:group];
            IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root
                                                     renderScale:renderScale.doubleValue];
            const NSUInteger factor = renderScale.unsignedIntegerValue;
            [h render];
            IPRAssertPixel(h.output, 48 * factor, 32 * factor, simd_make_float4(.5, 0, .5, 1), .01);
            IPRAssertPixel(h.output, 80 * factor, 32 * factor, IPRBlue, .01);
            IPRAssertPixel(h.output, 4 * factor, 4 * factor, IPRBlue, .01);
            fill.content = [[IPRSolidColorContent alloc] initWithPixelSize:fill.bounds.size color:IPRGreen];
            [h render];
            IPRAssertPixel(h.output, 48 * factor, 32 * factor, simd_make_float4(0, .5, .5, 1), .01);
        }
    }
}

- (void)testSourceHidingPreservesDirectReplaysAndOutputConsumers {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 160, 32);
    IPRLayer *container = [IPRLayer new];
    container.frame = CGRectMake(0, 0, 24, 24);
    container.filters = @[ [IPRIdentityFilter new] ];
    [root addSublayer:container];
    IPRLayer *source = solidPortalTestLayer(CGRectMake(0, 0, 24, 24), IPRRed);
    [container addSublayer:source];
    IPRPortalLayer *first = [IPRPortalLayer new];
    first.frame = CGRectMake(32, 0, 24, 24);
    first.sourceLayer = source;
    [root addSublayer:first];
    IPRPortalLayer *second = [IPRPortalLayer new];
    second.frame = CGRectMake(64, 0, 24, 24);
    second.sourceLayer = source;
    [root addSublayer:second];
    IPRPortalLayer *ancestor = [IPRPortalLayer new];
    ancestor.frame = CGRectMake(96, 0, 24, 24);
    ancestor.sourceLayer = container;
    [root addSublayer:ancestor];
    IPRLayer *output = [IPRLayer new];
    output.frame = CGRectMake(128, 0, 24, 24);
    output.content = [[IPRLayerOutputContent alloc]
        initWithOutput:[[IPRLayerOutput alloc] initWithSourceLayer:source
                                                        updateMode:IPRLayerOutputUpdateModeLive]];
    [root addSublayer:output];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    for (int frame = 0; frame < 4; ++frame) {
        [h render];
    }
    XCTAssertFalse(first.hidesSourceLayer);
    XCTAssertFalse(first.hidesSourceLayerInOtherPortals);
    first.hidesSourceLayer = YES;
    [h render];
    IPRAssertPixel(h.output, 12, 12, IPRClear, .01);
    for (NSUInteger x : {44, 76, 108, 140}) {
        IPRAssertPixel(h.output, x, 12, IPRRed, .01);
    }
    first.hidesSourceLayerInOtherPortals = YES;
    for (int frame = 0; frame < 4; ++frame) {
        [h render];
        IPRAssertPixel(h.output, 12, 12, IPRClear, .01);
        IPRAssertPixel(h.output, 108, 12, IPRClear, .01);
        for (NSUInteger x : {44, 76, 140}) {
            IPRAssertPixel(h.output, x, 12, IPRRed, .01);
        }
    }
    second.hidesSourceLayer = YES;
    [first removeFromSuperlayer];
    [h render];
    IPRAssertPixel(h.output, 12, 12, IPRClear, .01);
    IPRAssertPixel(h.output, 76, 12, IPRRed, .01);
    IPRAssertPixel(h.output, 108, 12, IPRRed, .01);
    second.sourceLayer = nil;
    [h render];
    IPRAssertPixel(h.output, 12, 12, IPRRed, .01);
    IPRAssertPixel(h.output, 76, 12, IPRClear, .01);
    IPRAssertPixel(h.output, 140, 12, IPRRed, .01);
    XCTAssertTrue(source.compositesInParent);
    IPRLayer *replacement = solidPortalTestLayer(CGRectMake(0, 0, 24, 24), IPRGreen);
    [root addSublayer:replacement];
    second.sourceLayer = replacement;
    [h render];
    IPRAssertPixel(h.output, 12, 12, IPRGreen, .01);
    IPRAssertPixel(h.output, 76, 12, IPRClear, .01);
    IPRAssertPixel(h.output, 140, 12, IPRRed, .01);
    // Once the portal follows its source, it replays and hides it.
    [second removeFromSuperlayer];
    [root addSublayer:second];
    [h render];
    IPRAssertPixel(h.output, 12, 12, IPRRed, .01);
    IPRAssertPixel(h.output, 76, 12, IPRGreen, .01);
    IPRAssertPixel(h.output, 140, 12, IPRRed, .01);
}

- (void)testHiddenBackdropSourceStillCapturesAtBothConsumerPositions {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 32);
    [root addSublayer:solidPortalTestLayer(CGRectMake(0, 0, 32, 32), IPRRed)];
    [root addSublayer:solidPortalTestLayer(CGRectMake(32, 0, 64, 32), IPRGreen)];
    IPRBackdropLayer *source = [IPRBackdropLayer new];
    source.frame = CGRectMake(0, 0, 24, 24);
    IPRMultiplyColorFilter *multiply = [IPRMultiplyColorFilter new];
    multiply.color = IPRColorMake(.5, .5, .5, 1);
    source.filters = @[ multiply ];
    [root addSublayer:source];
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(32, 0, 24, 24);
    portal.sourceLayer = source;
    portal.hidesSourceLayer = YES;
    [root addSublayer:portal];
    IPRLayer *output = [IPRLayer new];
    output.frame = CGRectMake(64, 0, 24, 24);
    output.content = [[IPRLayerOutputContent alloc]
        initWithOutput:[[IPRLayerOutput alloc] initWithSourceLayer:source
                                                        updateMode:IPRLayerOutputUpdateModeLive]];
    [root addSublayer:output];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [h render];
    IPRAssertPixel(h.output, 12, 12, IPRRed, .01);
    IPRAssertPixel(h.output, 44, 12, simd_make_float4(0, .5, 0, 1), .01);
    IPRAssertPixel(h.output, 76, 12, simd_make_float4(.5, 0, 0, 1), .01);
}

- (void)testSourceHidingResolvesInsideDetachedReplay {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 32);
    IPRLayer *container = [IPRLayer new];
    container.frame = root.bounds;
    IPRLayer *source = solidPortalTestLayer(CGRectMake(0, 0, 24, 24), IPRRed);
    [container addSublayer:source];
    IPRPortalLayer *inner = [IPRPortalLayer new];
    inner.frame = CGRectMake(32, 0, 24, 24);
    inner.sourceLayer = source;
    inner.hidesSourceLayer = YES;
    [container addSublayer:inner];
    IPRPortalLayer *outer = [IPRPortalLayer new];
    outer.frame = root.bounds;
    outer.sourceLayer = container;
    [root addSublayer:outer];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [h render];
    IPRAssertPixel(h.output, 12, 12, IPRClear, .01);
    IPRAssertPixel(h.output, 44, 12, IPRRed, .01);
    inner.hidesSourceLayer = NO;
    [h render];
    IPRAssertPixel(h.output, 12, 12, IPRRed, .01);
    IPRAssertPixel(h.output, 44, 12, IPRRed, .01);
}

- (void)testExternalSourceContentChangeReRasterizesOnlyThatContent {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 32);
    IPRLayer *sibling = solidPortalTestLayer(CGRectMake(52, 4, 24, 24), IPRBlue);
    [root addSublayer:sibling];
    IPRLayer *source = solidPortalTestLayer(CGRectMake(200, 100, 24, 24), IPRRed);
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(4, 4, 24, 24);
    portal.sourceLayer = source;
    [root addSublayer:portal];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    IPRAssertPixel(harness.output, 12, 12, IPRRed, .01);
    IPRAssertPixel(harness.output, 60, 12, IPRBlue, .01);
    // Same-size content change in a source that is not attached to the renderer's tree.
    ((IPRSolidColorContent *)source.content).color = IPRGreen;
    [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:source.content];
    NSUInteger frames = harness.output.frameCount;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(harness.output.frameCount, frames + 1, @"an external source change requests a frame");
    IPRAssertPixel(harness.output, 12, 12, IPRGreen, .01);
    IPRAssertPixel(harness.output, 60, 12, IPRBlue, .01);
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 1u, @"only the changed content is rasterized again");
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRebuilds, 0u);
    // Portal geometry changes over a static source touch no content at all.
    NSData *before = [[harness.output readback] copy];
    for (NSUInteger frame = 1; frame <= 4; ++frame) {
        portal.position = CGPointMake(16 + frame, 16);
        [harness render];
        XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 0u, @"frame %lu", (unsigned long)frame);
        XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRebuilds, 0u);
        IPRAssertPixel(harness.output, 12 + frame, 12, IPRGreen, .01);
        IPRAssertPixel(harness.output, 60, 12, IPRBlue, .01);
    }
    portal.position = CGPointMake(16, 16);
    [harness render];
    XCTAssertEqualObjects(before, [harness.output readback], @"moving back restores identical pixels");
    // Replacing the source shows the new source on the next frame.
    IPRLayer *replacement = solidPortalTestLayer(CGRectMake(0, 0, 24, 24), IPRWhite);
    portal.sourceLayer = replacement;
    [harness render];
    IPRAssertPixel(harness.output, 12, 12, IPRWhite, .01);
    ((IPRSolidColorContent *)replacement.content).color = IPRRed;
    [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:replacement.content];
    [harness render];
    IPRAssertPixel(harness.output, 12, 12, IPRRed, .01);
    ((IPRSolidColorContent *)source.content).color = IPRBlue;
    [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:source.content];
    frames = harness.output.frameCount;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(harness.output.frameCount, frames, @"a detached previous source no longer drives the renderer");
}

- (void)testExternalSourceChangeInvalidatesCachedGroupAboveNestedPortals {
    IPR_REQUIRE_METAL();
    for (int nested = 0; nested < 2; ++nested) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 128, 128);
        IPRLayer *group = [IPRLayer new];
        group.frame = CGRectMake(16, 16, 64, 64);
        IPRBlurFilter *blur = [IPRBlurFilter new];
        blur.radius = 2;
        group.filters = @[blur];
        [root addSublayer:group];
        IPRLayer *source = solidPortalTestLayer(CGRectMake(300, 300, 48, 48), IPRRed);
        IPRLayer *replayed = source;
        if (nested) {
            // external container -> inner portal -> external source
            IPRLayer *container = [IPRLayer new];
            container.frame = CGRectMake(400, 400, 48, 48);
            IPRPortalLayer *inner = [IPRPortalLayer new];
            inner.frame = CGRectMake(0, 0, 48, 48);
            inner.sourceLayer = source;
            [container addSublayer:inner];
            replayed = container;
        }
        IPRPortalLayer *portal = [IPRPortalLayer new];
        portal.frame = CGRectMake(8, 8, 48, 48);
        portal.sourceLayer = replayed;
        [group addSublayer:portal];
        IPRLayer *sibling = solidPortalTestLayer(CGRectMake(100, 100, 16, 16), IPRGreen);
        [root addSublayer:sibling];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
        [harness.renderer _setRecordsFrameMetrics:YES];
        [harness render];
        [harness render];
        XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].rasterCacheBytes, 0u, @"nested %d", nested);
        sibling.opacity = 0.5;
        [harness render];
        XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u, @"warm cache, nested %d", nested);
        IPRAssertPixel(harness.output, 48, 48, IPRRed, .02);
        ((IPRSolidColorContent *)source.content).color = IPRBlue;
        [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:source.content];
        [harness render];
        XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 0u, @"source change misses the group's cache, nested %d", nested);
        IPRAssertPixel(harness.output, 48, 48, IPRBlue, .02);
        [harness render];
        [harness render];
        XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u, @"cache re-admits the new pixels, nested %d", nested);
        IPRAssertPixel(harness.output, 48, 48, IPRBlue, .02);
    }
}

- (void)testNestedExternalSourceIsReleasedWhileRendererLives {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 48, 48);
    IPRLayer *container = [IPRLayer new];
    container.frame = CGRectMake(0, 0, 48, 48);
    IPRPortalLayer *inner = [IPRPortalLayer new];
    inner.frame = CGRectMake(0, 0, 24, 24);
    [container addSublayer:inner];
    IPRPortalLayer *outer = [IPRPortalLayer new];
    outer.frame = root.bounds;
    outer.sourceLayer = container;
    [root addSublayer:outer];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    @autoreleasepool {
        IPRLayer *source = solidPortalTestLayer(CGRectMake(0, 0, 24, 24), IPRRed);
        inner.sourceLayer = source;
        [harness render];
        IPRAssertPixel(harness.output, 12, 12, IPRRed, .01);
    }
    XCTAssertNil(inner.sourceLayer);
    NSUInteger frames = harness.output.frameCount;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(harness.output.frameCount, frames + 1, @"losing a nested source requests a redraw");
    IPRAssertPixel(harness.output, 12, 12, IPRClear, .01);
    inner.position = CGPointMake(20, 20);
    [harness render];
    IPRAssertPixel(harness.output, 12, 12, IPRClear, .01);
}

- (void)testLayoutChangeInsideExternalSourceTouchesNoContent {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 48);
    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(200, 200, 48, 48);
    IPRLayer *a = solidPortalTestLayer(CGRectMake(0, 0, 16, 16), IPRRed);
    IPRLayer *b = solidPortalTestLayer(CGRectMake(24, 0, 16, 16), IPRBlue);
    [source addSublayer:a];
    [source addSublayer:b];
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(0, 0, 48, 48);
    portal.sourceLayer = source;
    [root addSublayer:portal];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    IPRAssertPixel(harness.output, 8, 8, IPRRed, .01);
    IPRAssertPixel(harness.output, 32, 8, IPRBlue, .01);
    for (NSUInteger frame = 1; frame <= 3; ++frame) {
        b.position = CGPointMake(32, 8 + frame * 4);
        b.opacity = 1 - frame * 0.1;
        [harness render];
        XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 0u, @"frame %lu: layout changes inside the source must not re-rasterize", (unsigned long)frame);
        IPRAssertPixel(harness.output, 8, 8, IPRRed, .01);
    }
}

// MARK: - Match flags

/// A reparenting portal that hides its source and matches the source's position and transform.
static IPRPortalLayer *reparentingPortal(IPRLayer *source, CGRect frame) {
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = frame;
    portal.sourceLayer = source;
    portal.hidesSourceLayer = YES;
    portal.matchesPosition = YES;
    portal.matchesTransform = YES;
    return portal;
}

- (void)testMatchedReplayDrawsOverItsHiddenSourceWhereverThePortalIs {
    IPR_REQUIRE_METAL();
    for (NSNumber *scale in @[ @1, @2 ]) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 128, 64);
        root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size color:IPRWhite];
        IPRLayer *group = [IPRLayer new];
        group.anchorPoint = CGPointZero;
        group.frame = CGRectMake(64, 16, 16, 16);
        group.transform = CATransform3DMakeScale(2, 2, 1);
        IPRLayer *source = solidPortalTestLayer(CGRectMake(0, 0, 16, 16), IPRRed);
        [group addSublayer:source];
        [root addSublayer:group];
        IPRLayer *host = [IPRLayer new];
        host.frame = CGRectMake(8, 4, 48, 48);
        host.opacity = .5;
        [host addSublayer:reparentingPortal(source, CGRectMake(4, 4, 32, 32))];
        [root addSublayer:host];
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:scale.doubleValue];
        const NSUInteger factor = scale.unsignedIntegerValue;
        [h render];
        // The replay covers the source's 32 x 32 points at (64, 16), at the host's opacity; the source's
        // own placement is hidden.
        IPRAssertPixel(h.output, 66 * factor, 18 * factor, simd_make_float4(1, .5, .5, 1), .01);
        IPRAssertPixel(h.output, 94 * factor, 46 * factor, simd_make_float4(1, .5, .5, 1), .01);
        IPRAssertPixel(h.output, 98 * factor, 30 * factor, IPRWhite, .01);
        IPRAssertPixel(h.output, 20 * factor, 20 * factor, IPRWhite, .01);
        // The replay follows the source when only the source's superlayer moves.
        group.position = CGPointMake(32, 16);
        [h render];
        IPRAssertPixel(h.output, 34 * factor, 18 * factor, simd_make_float4(1, .5, .5, 1), .01);
        IPRAssertPixel(h.output, 80 * factor, 30 * factor, IPRWhite, .01);
    }
}

- (void)testReplayIgnoresSourceOpacityUnlessMatchedButKeepsItsHiddenState {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 32);
    IPRLayer *source = solidPortalTestLayer(CGRectMake(200, 100, 24, 24), IPRRed);
    source.opacity = 0;
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(4, 4, 24, 24);
    portal.sourceLayer = source;
    [root addSublayer:portal];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [h render];
    IPRAssertPixel(h.output, 16, 16, IPRRed, .01);
    source.compositesInParent = NO;
    [h render];
    IPRAssertPixel(h.output, 16, 16, IPRClear, .01);
    source.compositesInParent = YES;
    source.opacity = .5;
    portal.matchesOpacity = YES;
    [h render];
    IPRAssertPixel(h.output, 16, 16, simd_make_float4(.5, 0, 0, .5), .01);
}

/// Menu morph: the root-level container below everything holds a backdrop; two reparenting
/// portals of it, at different depths and complementary group opacities, each with an `opacityPair` filter
/// at amount 0, draw it where it is.
static IPRLayer *
complementaryReplayScene(CGFloat barOpacity, BOOL opacityPair, IPRLayer *__strong *containerOut) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 64);
    root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size color:IPRRed];
    IPRLayer *container = [IPRLayer new];
    container.frame = root.bounds;
    IPRBackdropLayer *glass = [IPRBackdropLayer new];
    glass.frame = CGRectMake(32, 16, 32, 32);
    IPRMultiplyColorFilter *half = [IPRMultiplyColorFilter new];
    half.color = IPRColorMake(.5, .5, .5, 1);
    glass.filters = @[ half ];
    [container addSublayer:glass];
    [root addSublayer:container];
    IPRLayer * (^reparenting)(CGRect, CGFloat) = ^IPRLayer *(CGRect hostFrame, CGFloat opacity) {
      IPRLayer *host = [IPRLayer new];
      host.frame = hostFrame;
      IPRLayer *view = [IPRLayer new];
      view.frame = host.bounds;
      view.opacity = opacity;
      if (opacityPair) {
          view.filters = @[ [IPROpacityPairFilter new] ];
      }
      [view addSublayer:reparentingPortal(container, view.bounds)];
      [host addSublayer:view];
      return host;
    };
    [root addSublayer:reparenting(CGRectMake(0, 0, 100, 40), barOpacity)];
    IPRLayer *cover = solidPortalTestLayer(CGRectMake(48, 16, 16, 32), IPRBlue);
    [root addSublayer:cover];
    [root addSublayer:reparenting(CGRectMake(12, 6, 104, 52), 1 - barOpacity)];
    if (containerOut) {
        *containerOut = container;
    }
    return root;
}

- (void)testComplementaryReplaysOfOneBackdropEachCaptureWhatIsBeneathThem {
    IPR_REQUIRE_METAL();
    const CGFloat b = .25;
    for (NSNumber *scale in @[ @1, @2 ]) {
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:complementaryReplayScene(b, YES, nil)
                                                 renderScale:scale.doubleValue];
        const NSUInteger factor = scale.unsignedIntegerValue;
        [h render];
        // The bar replay captures the red ground: 1 − b/2. The menu replay captures that, halves it and
        // composites at 1 − b over it: (1 − b/2)(1 + b)/2.
        const float left = (1 - b / 2) * (1 + b) / 2;
        IPRAssertPixel(h.output, 40 * factor, 32 * factor, simd_make_float4(left, 0, 0, 1), .01);
        // Under the cover only the menu replay is seen: it captures the blue cover, b + (1 − b)/2.
        IPRAssertPixel(h.output, 56 * factor, 32 * factor, simd_make_float4(0, 0, b + (1 - b) / 2, 1), .01);
        // The container's own placement is hidden, and the replays draw nothing outside the glass.
        IPRAssertPixel(h.output, 8 * factor, 8 * factor, IPRRed, .01);
        IPRAssertPixel(h.output, 80 * factor, 32 * factor, IPRRed, .01);
    }
}

- (void)testOpacityPairAtZeroOnAReparentingViewIsTheIdentity {
    IPR_REQUIRE_METAL();
    for (NSNumber *scale in @[ @1, @2 ]) {
        for (NSNumber *opacity in @[ @0, @.3, @1 ]) {
            IPRTestHarness *plain =
                [IPRTestHarness harnessWithLayer:complementaryReplayScene(opacity.doubleValue, NO, nil)
                                     renderScale:scale.doubleValue];
            IPRTestHarness *paired =
                [IPRTestHarness harnessWithLayer:complementaryReplayScene(opacity.doubleValue, YES, nil)
                                     renderScale:scale.doubleValue];
            [plain render];
            [paired render];
            XCTAssertEqualObjects(
                [plain.output readback], [paired.output readback], @"scale %@ opacity %@", scale, opacity
            );
        }
    }
}

- (void)testNestedReplayWithHiddenSourcesDrawsItsBackdropInsideTheOuterReplay {
    IPR_REQUIRE_METAL();
    for (NSNumber *scale in @[ @1, @2 ]) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 128, 64);
        root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size color:IPRRed];
        // The menu list content, placed elsewhere and hidden by the blob's portal of it.
        IPRLayer *list = [IPRLayer new];
        list.frame = CGRectMake(96, 0, 32, 32);
        IPRBackdropLayer *material = [IPRBackdropLayer new];
        material.frame = list.bounds;
        IPRMultiplyColorFilter *half = [IPRMultiplyColorFilter new];
        half.color = IPRColorMake(.5, .5, .5, 1);
        material.filters = @[ half ];
        [list addSublayer:material];
        [list addSublayer:solidPortalTestLayer(CGRectMake(0, 0, 8, 8), IPRGreen)];
        // The morph container below everything: a blob holding a portal of the list.
        IPRLayer *container = [IPRLayer new];
        container.frame = root.bounds;
        IPRLayer *blob = [IPRLayer new];
        blob.frame = CGRectMake(16, 16, 32, 32);
        IPRPortalLayer *inner = [IPRPortalLayer new];
        inner.frame = blob.bounds;
        inner.sourceLayer = list;
        inner.hidesSourceLayer = YES;
        [blob addSublayer:inner];
        [container addSublayer:blob];
        [root addSublayer:container];
        [root addSublayer:list];
        IPRLayer *host = [IPRLayer new];
        host.frame = CGRectMake(8, 4, 112, 56);
        [host addSublayer:reparentingPortal(container, host.bounds)];
        [root addSublayer:host];
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:scale.doubleValue];
        const NSUInteger factor = scale.unsignedIntegerValue;
        [h render];
        // The list's own placement is hidden.
        IPRAssertPixel(h.output, 112 * factor, 16 * factor, IPRRed, .01);
        // Inside the outer replay, on the container's blob, the list replays: its backdrop captures what
        // is beneath that replay, and its content draws over it.
        IPRAssertPixel(h.output, 40 * factor, 40 * factor, simd_make_float4(.5, 0, 0, 1), .01);
        IPRAssertPixel(h.output, 20 * factor, 20 * factor, IPRGreen, .01);
        IPRAssertPixel(h.output, 8 * factor, 8 * factor, IPRRed, .01);
    }
}

- (void)testMatchedTransformedReplayOfABackdropCapturesTheDestination {
    IPR_REQUIRE_METAL();
    for (NSNumber *scale in @[ @1, @2 ]) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 128, 64);
        root.content = [[IPRQuadrantContent alloc] initWithPixelSize:root.bounds.size
                                                             topLeft:IPRRed
                                                            topRight:IPRGreen
                                                          bottomLeft:IPRRed
                                                         bottomRight:IPRGreen];
        // The source is scaled by its superlayer; the matched replay takes that scale as its own transform.
        IPRLayer *group = [IPRLayer new];
        group.anchorPoint = CGPointZero;
        group.frame = CGRectMake(48, 16, 32, 32);
        group.transform = CATransform3DMakeScale(2, .5, 1);
        IPRLayer *source = [IPRLayer new];
        source.frame = group.bounds;
        IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
        backdrop.frame = source.bounds;
        IPRMultiplyColorFilter *multiply = [IPRMultiplyColorFilter new];
        multiply.color = IPRColorMake(.5, .5, .5, 1);
        backdrop.filters = @[ multiply ];
        [source addSublayer:backdrop];
        [group addSublayer:source];
        [root addSublayer:group];
        [root addSublayer:reparentingPortal(source, CGRectMake(0, 0, 32, 32))];
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:scale.doubleValue];
        const NSUInteger factor = scale.unsignedIntegerValue;
        [h render];
        IPRAssertPixel(h.output, 56 * factor, 24 * factor, simd_make_float4(.5, 0, 0, 1), .01);
        IPRAssertPixel(h.output, 100 * factor, 24 * factor, simd_make_float4(0, .5, 0, 1), .01);
        IPRAssertPixel(h.output, 100 * factor, 40 * factor, IPRGreen, .01);
    }
}

- (void)testMatchedTransformedReplayOfAHiddenSourceBackdropDraws {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 64);
    root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size color:IPRRed];
    IPRBackdropLayer *source = [IPRBackdropLayer new];
    source.frame = CGRectMake(48, 16, 32, 32);
    IPRMultiplyColorFilter *multiply = [IPRMultiplyColorFilter new];
    multiply.color = IPRColorMake(.5, .5, .5, 1);
    source.filters = @[ multiply ];
    [root addSublayer:source];
    // The portal's superlayer scales, so the matched replay of the backdrop carries the inverse scale.
    IPRLayer *host = [IPRLayer new];
    host.anchorPoint = CGPointZero;
    host.frame = CGRectMake(0, 0, 64, 32);
    host.transform = CATransform3DMakeScale(2, 2, 1);
    [host addSublayer:reparentingPortal(source, CGRectMake(0, 0, 32, 32))];
    [root addSublayer:host];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [h render];
    IPRAssertPixel(h.output, 64, 32, simd_make_float4(.5, 0, 0, 1), .01);
    IPRAssertPixel(h.output, 8, 8, IPRRed, .01);
}

- (void)testMatchedTransformedReplayJoinsItsBackdropGroup {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 64);
    root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size color:IPRRed];
    // A material held in place out of drawing, replayed locally and by a lift portal that matches it.
    IPRLayer *material = [IPRLayer new];
    material.anchorPoint = CGPointZero;
    material.frame = CGRectMake(48, 16, 32, 32);
    material.transform = CATransform3DMakeScale(1.25, 1.25, 1);
    IPRLayer *holder = [IPRLayer new];
    holder.compositesInParent = NO;
    IPRLayer *wrapper = [IPRLayer new];
    wrapper.frame = CGRectMake(0, 0, 32, 32);
    IPRBackdropLayer *resting = [IPRBackdropLayer new];
    resting.frame = wrapper.bounds;
    resting.groupName = @"resting";
    IPRMultiplyColorFilter *multiply = [IPRMultiplyColorFilter new];
    multiply.color = IPRColorMake(.5, .5, .5, 1);
    resting.filters = @[ multiply ];
    [wrapper addSublayer:resting];
    [holder addSublayer:wrapper];
    [material addSublayer:holder];
    IPRPortalLayer *local = [IPRPortalLayer new];
    local.frame = wrapper.frame;
    local.sourceLayer = wrapper;
    local.allowsBackdropGroups = YES;
    local.opacity = .5;
    [material addSublayer:local];
    [root addSublayer:material];
    IPRPortalLayer *lift = [IPRPortalLayer new];
    lift.frame = CGRectMake(0, 0, 32, 32);
    lift.sourceLayer = wrapper;
    lift.matchesPosition = YES;
    lift.matchesTransform = YES;
    lift.allowsBackdropGroups = YES;
    lift.opacity = .5;
    [root addSublayer:lift];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [h render];
    // Both replays read the group's one capture of the red ground: .5 + .5 × .5 over red at .5 each.
    IPRAssertPixel(h.output, 64 * 2, 32 * 2, simd_make_float4(.625, 0, 0, 1), .02);
}

// MARK: - Transformed backdrops

/// A 32-point backdrop multiplying by one half over a ground red on the left and green on the right.
static IPRLayer *transformedBackdropScene(CATransform3D transform, IPRBackdropLayer *__strong *backdropOut) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 64);
    root.content = [[IPRQuadrantContent alloc] initWithPixelSize:root.bounds.size
                                                         topLeft:IPRRed
                                                        topRight:IPRGreen
                                                      bottomLeft:IPRRed
                                                     bottomRight:IPRGreen];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(48, 16, 32, 32);
    backdrop.transform = transform;
    IPRMultiplyColorFilter *multiply = [IPRMultiplyColorFilter new];
    multiply.color = IPRColorMake(.5, .5, .5, 1);
    backdrop.filters = @[ multiply ];
    [root addSublayer:backdrop];
    if (backdropOut) {
        *backdropOut = backdrop;
    }
    return root;
}

- (void)testRotatedBackdropFiltersWhatIsBeneathItsShape {
    IPR_REQUIRE_METAL();
    for (NSNumber *scale in @[ @1, @2 ]) {
        IPRTestHarness *h = [IPRTestHarness
            harnessWithLayer:transformedBackdropScene(CATransform3DMakeRotation(M_PI_4, 0, 0, 1), nil)
                 renderScale:scale.doubleValue];
        const NSUInteger f = scale.unsignedIntegerValue;
        [h render];
        // The rotated square, centred on (64, 32), reaches 22.6 points along each axis.
        IPRAssertPixel(h.output, 54 * f, 32 * f, simd_make_float4(.5, 0, 0, 1), .02);
        IPRAssertPixel(h.output, 74 * f, 32 * f, simd_make_float4(0, .5, 0, 1), .02);
        IPRAssertPixel(h.output, 60 * f, 14 * f, simd_make_float4(.5, 0, 0, 1), .02);
        // Inside its bounding box but outside the diamond, the ground is untouched.
        IPRAssertPixel(h.output, 50 * f, 18 * f, IPRRed, .02);
        IPRAssertPixel(h.output, 78 * f, 46 * f, IPRGreen, .02);
    }
}

- (void)testScaledBackdropFiltersWhatIsBeneathItsShape {
    IPR_REQUIRE_METAL();
    for (NSNumber *scale in @[ @1, @2 ]) {
        IPRTestHarness *h =
            [IPRTestHarness harnessWithLayer:transformedBackdropScene(CATransform3DMakeScale(2, .5, 1), nil)
                                 renderScale:scale.doubleValue];
        const NSUInteger f = scale.unsignedIntegerValue;
        [h render];
        // Scaled about its centre (64, 32): 64 points wide, 16 tall.
        IPRAssertPixel(h.output, 34 * f, 32 * f, simd_make_float4(.5, 0, 0, 1), .02);
        IPRAssertPixel(h.output, 94 * f, 32 * f, simd_make_float4(0, .5, 0, 1), .02);
        IPRAssertPixel(h.output, 60 * f, 20 * f, IPRRed, .02);
        IPRAssertPixel(h.output, 28 * f, 32 * f, IPRRed, .02);
    }
}

/// A lens-like material: a glass backdrop with its distance-field shape and dispersion, and a
/// backdrop-aware vibrant row over it.
static IPRLayer *lensMaterial(IPRLayer *selectedRow) {
    IPRLayer *material = [IPRLayer new];
    material.frame = CGRectMake(0, 0, 64, 128);
    IPRBackdropLayer *glassLayer = [IPRBackdropLayer new];
    glassLayer.frame = material.bounds;
    IPRSDFLayer *shape = [IPRSDFLayer new];
    shape.frame = glassLayer.bounds;
    shape.effect = [IPRSDFOutputEffect new];
    [shape addSublayer:IPRMakeSDFElement(CGRectMake(8, 8, 48, 112), 0, IPRCornerCurveCircular)];
    shape.compositesInParent = NO;
    [glassLayer addSublayer:shape];
    IPRGlassForegroundFilter *glass = [IPRGlassForegroundFilter new];
    glass.shape = shape;
    glass.refractionAmount = 0;
    glass.aberrationHeight = 0;
    glass.edgeEnd = 0;
    glass.edgeOpacityStart = 1;
    glass.edgeOpacityEnd = 0;
    glass.aberrationAmount = 18;
    glass.aberrationAngle = M_PI_2;
    glass.aberrationOffset = 40;
    glass.edgeStart = -28;
    glassLayer.filters = @[ [IPRIdentityFilter new], glass ];
    [material addSublayer:glassLayer];
    IPRLayer *row = [IPRLayer new];
    row.frame = CGRectMake(16, 48, 32, 32);
    IPRVibrantColorMatrixFilter *vibrant = [IPRVibrantColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = .5;
    vibrant.colorMatrix = matrix;
    vibrant.backdropAware = YES;
    row.filters = @[ vibrant ];
    [row addSublayer:solidPortalTestLayer(row.bounds, IPRWhite)];
    [material addSublayer:row];
    // The selected row, a backdrop elsewhere in the scene, replayed where it is: inside a transformed
    // replay of the material, its matched replay carries the inverse transform.
    IPRPortalLayer *content = [IPRPortalLayer new];
    content.frame = material.bounds;
    content.sourceLayer = selectedRow;
    content.hidesSourceLayer = YES;
    content.matchesOpacity = YES;
    content.matchesPosition = YES;
    content.matchesTransform = YES;
    [material addSublayer:content];
    return material;
}

static IPRBackdropLayer *selectedRow(void) {
    IPRBackdropLayer *row = [IPRBackdropLayer new];
    row.frame = CGRectMake(88, 84, 16, 8);
    IPRMultiplyColorFilter *multiply = [IPRMultiplyColorFilter new];
    multiply.color = IPRColorMake(.5, .5, .5, 1);
    row.filters = @[ multiply ];
    return row;
}

static IPRLayer *lensRoot(void) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 160, 128);
    root.content = [[IPRQuadrantContent alloc] initWithPixelSize:root.bounds.size
                                                         topLeft:simd_make_float4(0, 0, 0, 1)
                                                        topRight:IPRWhite
                                                      bottomLeft:IPRRed
                                                     bottomRight:IPRBlue];
    return root;
}

// The lift portal of a lens: a matched replay whose transform comes from the material's superlayer
// draws what a transformed portal of the same material draws.
- (void)testMatchedTransformedReplayOfALensMaterialDrawsAsATransformedPortal {
    IPR_REQUIRE_METAL();
    const CATransform3D scale = CATransform3DMakeScale(1.5, .75, 1);
    // The reference: the material replayed by a portal carrying the transform.
    IPRLayer *reference = lensRoot();
    IPRBackdropLayer *referenceRow = selectedRow();
    [reference addSublayer:referenceRow];
    IPRLayer *referenceMaterial = lensMaterial(referenceRow);
    IPRPortalLayer *transformed = [IPRPortalLayer new];
    transformed.anchorPoint = CGPointZero;
    transformed.frame = CGRectMake(16, 16, 64, 128);
    alignReplayToOrigin(transformed);
    transformed.transform = scale;
    transformed.sourceLayer = referenceMaterial;
    [reference addSublayer:transformed];
    // The lens: the material in place under a transformed superlayer, kept out of drawing, and
    // matched by a portal at the root.
    IPRLayer *lens = lensRoot();
    IPRBackdropLayer *row = selectedRow();
    [lens addSublayer:row];
    IPRLayer *group = [IPRLayer new];
    group.anchorPoint = CGPointZero;
    group.frame = CGRectMake(16, 16, 64, 128);
    group.transform = scale;
    group.compositesInParent = NO;
    IPRLayer *material = lensMaterial(row);
    [group addSublayer:material];
    [lens addSublayer:group];
    IPRPortalLayer *lift = [IPRPortalLayer new];
    lift.frame = CGRectMake(0, 0, 64, 128);
    lift.sourceLayer = material;
    lift.matchesPosition = YES;
    lift.matchesTransform = YES;
    [lens addSublayer:lift];
    IPRTestHarness *expected = [IPRTestHarness harnessWithLayer:reference renderScale:2];
    IPRTestHarness *actual = [IPRTestHarness harnessWithLayer:lens renderScale:2];
    [expected render];
    [actual render];
    size_t differing = 0;
    for (NSUInteger y = 0; y < 256; y += 2) {
        for (NSUInteger x = 0; x < 320; x += 2) {
            const simd_float4 a = [expected.output pixelAtX:x y:y];
            const simd_float4 b = [actual.output pixelAtX:x y:y];
            differing += simd_reduce_max(simd_abs(a - b)) > 2.0f / 255;
        }
    }
    XCTAssertEqual(differing, 0u);
    // And it is not black: the glass passes the ground through where it does not disperse.
    const simd_float4 inside = [actual.output pixelAtX:2 * 100 y:2 * 30];
    XCTAssertGreaterThan(inside.x + inside.y + inside.z, .5f);
    // The selected row replays inside the lens where it is, multiplying what is beneath it there.
    const simd_float4 replayed = [actual.output pixelAtX:2 * 96 y:2 * 88];
    XCTAssertLessThan(replayed.z, .75f);
}

@end
