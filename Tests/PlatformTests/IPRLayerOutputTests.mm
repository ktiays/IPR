//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <XCTest/XCTest.h>
#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRLayerOutputContent.h"
#import "include/IPRPortalLayer.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRSDFLayer.h"
#include <cmath>
#include <cstring>

@interface IPRLayerOutputTests : XCTestCase
@end
@implementation IPRLayerOutputTests
- (void)testLiveAndFrozenOutputsHaveDifferentUpdateSemantics {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 32);
    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(0, 0, 24, 24);
    IPRSolidColorContent *color = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(24, 24) color:simd_make_float4(1, 0, 0, 1)];
    source.content = color;
    [root addSublayer:source];
    IPRLayerOutput *live = [[IPRLayerOutput alloc] initWithSourceLayer:source updateMode:IPRLayerOutputUpdateModeLive];
    IPRLayerOutput *frozen = [[IPRLayerOutput alloc] initWithSourceLayer:source updateMode:IPRLayerOutputUpdateModeManual];
    for (NSUInteger index = 0; index < 2; ++index) {
        IPRLayer *copy = [IPRLayer new];
        copy.frame = CGRectMake(32 + 32 * index, 0, 24, 24);
        copy.content = [[IPRLayerOutputContent alloc] initWithOutput:index ? frozen : live];
        [root addSublayer:copy];
    }
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness render];
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:40 y:12].r, 1, .01);
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:72 y:12].r, 1, .01);
    color.color = simd_make_float4(0, 1, 0, 1);
    [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:color];
    [harness render];
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:40 y:12].g, 1, .01);
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:72 y:12].r, 1, .01);
    [frozen requestUpdate];
    [harness render];
    XCTAssertEqualWithAccuracy([harness.output pixelAtX:72 y:12].g, 1, .01);
}

/// A source that draws less than its bounds (its raster is its drawn extent)
/// publishes its pixels where it drew them within its bounds: a consumer that shows
/// the output over the bounds' size places them there and leaves the rest transparent.
- (void)testOutputOfASourceDrawingLessThanItsBoundsKeepsItsPlacement {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 80);
    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(0, 0, 64, 32);
    source.clipToBounds = YES;
    source.compositesInParent = NO;
    IPRLayer *square = [IPRLayer new];
    square.frame = CGRectMake(40, 8, 16, 16);
    square.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 16) color:IPRRed];
    [source addSublayer:square];
    [root addSublayer:source];
    IPRLayerOutput *live = [[IPRLayerOutput alloc] initWithSourceLayer:source updateMode:IPRLayerOutputUpdateModeLive];
    IPRLayer *copy = [IPRLayer new];
    copy.frame = CGRectMake(0, 40, 64, 32);
    copy.content = [[IPRLayerOutputContent alloc] initWithOutput:live];
    [root addSublayer:copy];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness render];
    [harness render];
    // The square lies at (40, 48)–(56, 64) points, (80, 96)–(112, 128) pixels.
    IPRAssertPixel(harness.output, 82, 98, IPRRed, .01);
    IPRAssertPixel(harness.output, 110, 126, IPRRed, .01);
    IPRAssertPixel(harness.output, 78, 98, IPRClear, .01);
    IPRAssertPixel(harness.output, 82, 94, IPRClear, .01);
    IPRAssertPixel(harness.output, 20, 100, IPRClear, .01);
}

- (void)testFrozenOutputSurvivesSourceRemovalAndRejectsUnavailableRefresh {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 32);
    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(0, 0, 24, 24);
    source.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(24, 24) color:IPRRed];
    [root addSublayer:source];
    IPRLayerOutput *output = [[IPRLayerOutput alloc] initWithSourceLayer:source updateMode:IPRLayerOutputUpdateModeManual];
    IPRLayer *copy = [IPRLayer new];
    copy.frame = CGRectMake(32, 0, 24, 24);
    copy.content = [[IPRLayerOutputContent alloc] initWithOutput:output];
    [root addSublayer:copy];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [h render];
    [source removeFromSuperlayer];
    source = nil;
    [h render];
    [h render];
    IPRAssertPixel(h.output, 40, 12, IPRRed, .01);
    [output requestUpdate];
    [h render];
    // A failed refresh must not silently return the previous frozen frame.
    auto pixel = [h.output pixelAtX:40 y:12];
    XCTAssertEqualWithAccuracy(pixel.g, 0, .01);
    XCTAssertEqualWithAccuracy(pixel.r, pixel.b, .01);
    XCTAssertEqualWithAccuracy(pixel.a, 1, .01);
}

- (void)testOutputFeedbackCycleLeavesIndependentSiblingVisible {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 32);
    IPRLayer *a = [IPRLayer new];
    a.frame = CGRectMake(0, 0, 24, 24);
    IPRLayer *b = [IPRLayer new];
    b.frame = CGRectMake(32, 0, 24, 24);
    a.content = [[IPRLayerOutputContent alloc] initWithOutput:[[IPRLayerOutput alloc] initWithSourceLayer:b updateMode:IPRLayerOutputUpdateModeLive]];
    b.content = [[IPRLayerOutputContent alloc] initWithOutput:[[IPRLayerOutput alloc] initWithSourceLayer:a updateMode:IPRLayerOutputUpdateModeLive]];
    [root addSublayer:a];
    [root addSublayer:b];
    IPRLayer *valid = [IPRLayer new];
    valid.frame = CGRectMake(64, 0, 24, 24);
    valid.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(24, 24) color:IPRGreen];
    [root addSublayer:valid];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [h render];
    IPRAssertPixel(h.output, 72, 12, IPRGreen, .01);
    for (NSUInteger x : {8u, 40u}) {
        auto pixel = [h.output pixelAtX:x y:12];
        XCTAssertEqualWithAccuracy(pixel.g, 0, .01);
        XCTAssertEqualWithAccuracy(pixel.r, pixel.b, .01);
        XCTAssertEqualWithAccuracy(pixel.a, 1, .01);
    }
}

- (void)testOutputCannotBeUsedByAnotherRenderer {
    IPR_REQUIRE_METAL();
    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(0, 0, 24, 24);
    source.content = [[IPRSolidColorContent alloc] initWithPixelSize:source.bounds.size color:IPRRed];
    IPRLayerOutput *output = [[IPRLayerOutput alloc] initWithSourceLayer:source updateMode:IPRLayerOutputUpdateModeManual];
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 48, 24);
    [root addSublayer:source];
    IPRLayer *copy = [IPRLayer new];
    copy.frame = CGRectMake(24, 0, 24, 24);
    copy.content = [[IPRLayerOutputContent alloc] initWithOutput:output];
    [root addSublayer:copy];
    IPRTestHarness *first = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [first render];
    IPRAssertPixel(first.output, 36, 12, IPRRed, .01);
    IPRTestHarness *second = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [second render];
    auto pixel = [second.output pixelAtX:36 y:12];
    XCTAssertEqualWithAccuracy(pixel.r, pixel.b, .01);
    XCTAssertEqualWithAccuracy(pixel.g, 0, .01);
}

- (void)testDistanceOutputAndPortalPreserveEncodingAndShareProduction {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 32);
    IPRSDFLayer *source = [IPRSDFLayer new];
    source.frame = CGRectMake(0, 0, 32, 32);
    source.effect = [IPRSDFOutputEffect new];
    [source addSublayer:IPRMakeSDFCircle(CGPointMake(16, 16), 8)];
    [root addSublayer:source];
    IPRLayerOutput *output = [[IPRLayerOutput alloc] initWithSourceLayer:source
                                                              updateMode:IPRLayerOutputUpdateModeLive];
    NSMutableArray<IPRIdentityFilter *> *captures = [NSMutableArray array];
    for (NSUInteger index = 0; index < 3; ++index) {
        IPRLayer *copy;
        if (index == 2) {
            IPRPortalLayer *portal = [IPRPortalLayer new];
            portal.sourceLayer = source;
            copy = portal;
        } else {
            copy = [IPRLayer new];
            copy.content = [[IPRLayerOutputContent alloc] initWithOutput:output];
        }
        copy.frame = CGRectMake(32 * (index + 1), 0, 32, 32);
        copy.opacity = .2;
        IPRIdentityFilter *capture = [IPRIdentityFilter new];
        // Preserve pixels before the borrowed filter input returns to the pool.
        capture.snapshotsInput = YES;
        [captures addObject:capture];
        copy.filters = @[ capture ];
        [root addSublayer:copy];
    }
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [h render];
    XCTAssertEqual(captures[0].capturedTexture, captures[1].capturedTexture);
    for (IPRIdentityFilter *capture in captures) {
        XCTAssertEqual(capture.capturedEncoding.kind, IPRRenderContentKindField);
        IPRTextureReadback *pixels = [[IPRTextureReadback alloc] initWithTexture:capture.inputSnapshot
                                                                          device:h.device];
        // The field covers its domain, which a portal's raster starts at, beyond the layer's bounds:
        // its deepest texel is the circle's centre.
        double deepest = INFINITY;
        float alpha = 0;
        for (NSUInteger y = 0; y < pixels.height; ++y) {
            for (NSUInteger x = 0; x < pixels.width; ++x) {
                if ([pixels isValidAtX:x y:y] && [pixels distanceAtX:x y:y] < deepest) {
                    deepest = [pixels distanceAtX:x y:y];
                    alpha = [pixels pixelAtX:x y:y].a;
                }
            }
        }
        XCTAssertEqualWithAccuracy(deepest, hypot(.5, .5) - 8, .02);
        XCTAssertEqualWithAccuracy(alpha, 1, .001);
    }
}

- (void)testBackdropPrefixFeedbackIsDiagnosedWithoutPreviousFrameFallback {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 32);
    IPRBackdropLayer *capture = [IPRBackdropLayer new];
    capture.frame = CGRectMake(0, 0, 24, 24);
    capture.filters = @[[IPRIdentityFilter new]];
    IPRLayer *copy = [IPRLayer new];
    copy.frame = capture.frame;
    copy.content = [[IPRLayerOutputContent alloc] initWithOutput:
        [[IPRLayerOutput alloc] initWithSourceLayer:capture updateMode:IPRLayerOutputUpdateModeLive]];
    [root addSublayer:copy];
    [root addSublayer:capture];
    IPRLayer *valid = [IPRLayer new];
    valid.frame = CGRectMake(32, 0, 24, 24);
    valid.content = [[IPRSolidColorContent alloc] initWithPixelSize:valid.bounds.size color:IPRGreen];
    [root addSublayer:valid];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    for (NSUInteger frame = 0; frame < 2; ++frame) {
        [h render];
        IPRAssertPixel(h.output, 40, 12, IPRGreen, .01);
        auto pixel = [h.output pixelAtX:8 y:12];
        XCTAssertEqualWithAccuracy(pixel.r, pixel.b, .01);
        XCTAssertEqualWithAccuracy(pixel.g, 0, .01);
        XCTAssertEqualWithAccuracy(pixel.a, 1, .01);
    }
}
/// A source whose left edge computes one ulp below a pixel boundary (2.333… points at 3x is
/// 6.999… pixels) is rasterized one pixel wider than the layer; its output is the layer's own
/// pixels, so its consumer shows the same pixels as for a source at a whole-pixel offset.
- (void)testOutputOfASourceJustOffThePixelGridIsNotStretched {
    IPR_REQUIRE_METAL();
    const double offPixel = std::nextafter(7.0 / 3.0, 0.0);
    XCTAssertLessThan(offPixel * 3, 7.0, @"the source's edge must compute below the pixel boundary");
    const auto render = [](double sourceX) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 160, 40);
        IPRLayer *source = [IPRLayer new];
        source.frame = CGRectMake(sourceX, 4, 64, 32);
        source.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(192, 96) topLeft:simd_make_float4(1, 0, 0, 1)
            topRight:simd_make_float4(0, 1, 0, 1) bottomLeft:simd_make_float4(0, 0, 1, 1) bottomRight:simd_make_float4(1, 1, 0, 1)];
        [root addSublayer:source];
        IPRLayer *copy = [IPRLayer new];
        copy.frame = CGRectMake(88, 4, 64, 32);
        copy.content = [[IPRLayerOutputContent alloc] initWithOutput:
            [[IPRLayerOutput alloc] initWithSourceLayer:source updateMode:IPRLayerOutputUpdateModeLive]];
        [root addSublayer:copy];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:3];
        return [[IPRTextureReadback alloc] initWithTexture:[harness render].texture device:harness.device];
    };
    IPRTextureReadback *offGrid = render(offPixel);
    IPRTextureReadback *onGrid = render(2);
    // The consumer's pixels: 64 x 32 points at (88, 4), 3x.
    const auto *a = static_cast<const uint8_t *>(offGrid.data.bytes);
    const auto *b = static_cast<const uint8_t *>(onGrid.data.bytes);
    size_t differing = 0;
    for (NSUInteger y = 12; y < 108; ++y) {
        for (NSUInteger x = 264; x < 456; ++x) {
            const size_t index = (y * offGrid.width + x) * 4;
            differing += std::memcmp(a + index, b + index, 4) != 0;
        }
    }
    XCTAssertEqual(differing, 0u, @"the consumer shows the source's pixels unstretched");
}
/// A source whose bounds lie off the target's pixel grid (0.1 points from it, 0.3 pixels at 3x) is
/// rasterized on that grid, one pixel wider than its bounds; a consumer at the same pixel phase shows
/// the source's own pixels: the output is placed where the source drew it relative to its bounds,
/// never stretched into the bounds' frame.
- (void)testOutputOfARasterWiderThanItsBoundsIsPlacedNotStretched {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 200, 40);
    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(4.1, 4, 64, 32);
    IPRLayer *fill = [IPRLayer new];
    fill.frame = CGRectMake(0, 0, 64, 32);
    fill.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(192, 96) color:simd_make_float4(0, 0, 1, 1)];
    [source addSublayer:fill];
    IPRLayer *square = [IPRLayer new];
    square.frame = CGRectMake(8.2, 6, 40, 20);
    square.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(120, 60) topLeft:simd_make_float4(1, 0, 0, 1)
        topRight:simd_make_float4(0, 1, 0, 1) bottomLeft:simd_make_float4(0, 0, 1, 1) bottomRight:simd_make_float4(1, 1, 0, 1)];
    [source addSublayer:square];
    [root addSublayer:source];
    IPRLayer *copy = [IPRLayer new];
    copy.frame = CGRectMake(104.1, 4, 64, 32);
    copy.content = [[IPRLayerOutputContent alloc] initWithOutput:
        [[IPRLayerOutput alloc] initWithSourceLayer:source updateMode:IPRLayerOutputUpdateModeLive]];
    [root addSublayer:copy];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:3];
    [harness render];
    IPRTextureReadback *readback = [[IPRTextureReadback alloc] initWithTexture:[harness render].texture device:harness.device];
    const auto *pixels = static_cast<const uint8_t *>(readback.data.bytes);
    // The source's pixels, 4.1 to 68.1 points, and the consumer's 300 pixels to the right.
    int largest = 0;
    for (NSUInteger y = 12; y < 108; ++y) {
        for (NSUInteger x = 12; x < 205; ++x) {
            for (NSUInteger channel = 0; channel < 4; ++channel) {
                const int a = pixels[(y * readback.width + x) * 4 + channel];
                const int b = pixels[(y * readback.width + x + 300) * 4 + channel];
                largest = std::max(largest, std::abs(a - b));
            }
        }
    }
    XCTAssertLessThanOrEqual(largest, 1, @"the consumer shows the source's pixels where it drew them");
}
@end
