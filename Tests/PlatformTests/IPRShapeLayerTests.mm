//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

//
//  IPRShapeLayer: fill color and fractional coverage, stroke over fill (opaque and translucent),
//  snapshot semantics of `path`, and invalidation on bounds change.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"

#import "include/IPRPath.h"
#import "include/IPRShapeLayer.h"

@interface IPRShapeLayerTests : XCTestCase
@end

@implementation IPRShapeLayerTests

- (IPRTestOutput *)_renderShape:(void (^)(IPRShapeLayer *shape))configure {
    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 100, 100);
    IPRShapeLayer *shape = [[IPRShapeLayer alloc] init];
    shape.frame = CGRectMake(10, 10, 80, 80);
    configure(shape);
    [root addSublayer:shape];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    return [harness render];
}

- (void)testFillColorAndFractionalCoverage {
    IPR_REQUIRE_METAL();
    IPRTestOutput *output = [self _renderShape:^(IPRShapeLayer *shape) {
        // Local rect (5.5, 5, 40, 40): its left edge covers half of the pixel column at x = 15.
        shape.path = [IPRPath pathWithRect:CGRectMake(5.5, 5, 40, 40)];
        shape.fillColor = IPRTestColor(simd_make_float4(1, 0, 0, 1));
    }];
    IPRAssertPixel(output, 30, 30, IPRRed, 1.0 / 255.0);
    IPRAssertPixel(output, 5, 5, IPRClear, 1.0 / 255.0);
    IPRAssertPixel(output, 15, 30, simd_make_float4(0.5, 0, 0, 0.5), 1.5 / 255.0);
    IPRAssertPixel(output, 14, 30, IPRClear, 1.0 / 255.0);
    IPRAssertPixel(output, 16, 30, IPRRed, 1.0 / 255.0);
}

- (void)testStrokeOverFill {
    IPR_REQUIRE_METAL();
    IPRTestOutput *opaque = [self _renderShape:^(IPRShapeLayer *shape) {
        shape.path = [IPRPath pathWithRect:CGRectMake(10, 10, 40, 40)];
        shape.fillColor = IPRTestColor(simd_make_float4(1, 0, 0, 1));
        shape.stroke = [[IPRPathStrokeStyle alloc] initWithWidth:4];
        shape.strokeColor = IPRTestColor(simd_make_float4(0, 1, 0, 1));
    }];
    // Stroke band [8, 12] around the rect's left edge at x = 10 (local): pixel 20 in the output.
    IPRAssertPixel(opaque, 20, 40, IPRGreen, 1.0 / 255.0);
    IPRAssertPixel(opaque, 19, 40, IPRGreen, 1.0 / 255.0);
    IPRAssertPixel(opaque, 22, 40, IPRRed, 1.0 / 255.0);
    IPRAssertPixel(opaque, 17, 40, IPRClear, 1.0 / 255.0);
    IPRTestOutput *translucent = [self _renderShape:^(IPRShapeLayer *shape) {
        shape.path = [IPRPath pathWithRect:CGRectMake(10, 10, 40, 40)];
        shape.fillColor = IPRTestColor(simd_make_float4(1, 0, 0, 1));
        shape.stroke = [[IPRPathStrokeStyle alloc] initWithWidth:4];
        shape.strokeColor = IPRTestColor(simd_make_float4(0, 1, 0, 0.5));
    }];
    // Inside the fill under the stroke: 0.5 green over red = (0.5, 0.5, 0, 1). Outside: half green.
    IPRAssertPixel(translucent, 21, 40, simd_make_float4(0.5, 0.5, 0, 1), 1.5 / 255.0);
    IPRAssertPixel(translucent, 18, 40, simd_make_float4(0, 0.5, 0, 0.5), 1.5 / 255.0);
    IPRTestOutput *strokeOnly = [self _renderShape:^(IPRShapeLayer *shape) {
        shape.path = [IPRPath pathWithRect:CGRectMake(10, 10, 40, 40)];
        shape.fills = NO;
        shape.stroke = [[IPRPathStrokeStyle alloc] initWithWidth:4];
        shape.strokeColor = IPRTestColor(simd_make_float4(0, 1, 0, 1));
    }];
    IPRAssertPixel(strokeOnly, 30, 40, IPRClear, 1.0 / 255.0);
    IPRAssertPixel(strokeOnly, 20, 40, IPRGreen, 1.0 / 255.0);
}

- (void)testPathIsCopiedOnSetAndGet {
    IPR_REQUIRE_METAL();
    IPRPath *path = [IPRPath pathWithRect:CGRectMake(10, 10, 20, 20)];
    IPRTestOutput *output = [self _renderShape:^(IPRShapeLayer *shape) {
        shape.path = path;
        [path applyTransform:CGAffineTransformMakeTranslation(40, 0)];       // after set: no effect
        [shape.path applyTransform:CGAffineTransformMakeTranslation(40, 0)];  // a copy: no effect
        shape.fillColor = IPRTestColor(simd_make_float4(0, 0, 1, 1));
    }];
    IPRAssertPixel(output, 30, 30, IPRBlue, 1.0 / 255.0);
    IPRAssertPixel(output, 70, 30, IPRClear, 1.0 / 255.0);
}

- (void)testBoundsChangeRerenders {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 100, 100);
    IPRShapeLayer *shape = [[IPRShapeLayer alloc] init];
    shape.frame = CGRectMake(0, 0, 100, 100);
    shape.path = [IPRPath pathWithRect:CGRectMake(10, 10, 20, 20)];
    shape.fillColor = IPRTestColor(simd_make_float4(1, 1, 1, 1));
    [root addSublayer:shape];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *first = [harness render];
    IPRAssertPixel(first, 20, 20, IPRWhite, 1.0 / 255.0);
    // Moving the bounds origin shifts the raster domain: the path stays at local (10, 10).
    shape.bounds = CGRectMake(10, 10, 100, 100);
    IPRTestOutput *second = [harness render];
    IPRAssertPixel(second, 10, 10, IPRWhite, 1.0 / 255.0);
    IPRAssertPixel(second, 25, 25, IPRClear, 1.0 / 255.0);
    XCTAssertEqual(second.frameCount, 2u);
}

- (void)testTransparentFillHasNoContentUntilItBecomesVisible {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 32, 32);
    root.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:IPRRed];
    IPRShapeLayer *shape = [IPRShapeLayer new];
    shape.frame = CGRectMake(4, 4, 16, 16);
    shape.path = [IPRPath pathWithRect:CGRectMake(0, 0, 16, 16)];
    shape.fillColor = IPRColorMake(0, 0, 1, 0);
    [root addSublayer:shape];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 1u, @"only the root's solid content is rasterized");
    IPRAssertPixel(harness.output, 8, 8, IPRRed, .01);
    shape.fillColor = IPRColorMake(0, 0, 1, 1);
    [harness render];
    IPRAssertPixel(harness.output, 8, 8, IPRBlue, .01);
    shape.fillColor = IPRColorMake(0, 0, 1, 0);
    [harness render];
    IPRAssertPixel(harness.output, 8, 8, IPRRed, .01);
    // Leaving the atlas repacks it (the root's content is rendered again); the empty shape itself
    // is never rasterized, so the following frame touches nothing.
    XCTAssertLessThanOrEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 1u);
    [root setNeedsRedraw];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 0u, @"a shape that draws nothing leaves the atlas untouched");
    IPRAssertPixel(harness.output, 8, 8, IPRRed, .01);
}

@end
