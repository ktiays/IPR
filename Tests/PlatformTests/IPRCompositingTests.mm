//
//  Created by ktiays on 2026/9/19.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRPortalLayer.h"
#import "include/IPRMultiplyColorFilter.h"
#import "include/IPRLayerOutputContent.h"

static IPRLayer *colorLayer(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

@interface IPRCompositingTests : XCTestCase
@end

@implementation IPRCompositingTests

- (void)testDestinationOutUsesSourceAlphaAndOpacityOnceForSubtree {
    IPR_REQUIRE_METAL();
    IPRLayer *root = colorLayer(CGRectMake(0, 0, 64, 32), IPRRed);
    IPRLayer *mask = [IPRLayer new];
    mask.frame = root.bounds;
    mask.opacity = 0.5;
    mask.compositingMode = IPRCompositingModeDestinationOut;
    [mask addSublayer:colorLayer(CGRectMake(4, 4, 24, 24), IPRBlue)];
    [mask addSublayer:colorLayer(CGRectMake(16, 4, 24, 24), IPRBlue)];
    [mask addSublayer:colorLayer(CGRectMake(44, 4, 12, 24), simd_make_float4(0, 0.5, 0, 0.5))];
    [root addSublayer:mask];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *output = [harness render];
    IPRAssertPixel(output, 8, 12, (simd_make_float4(0.5, 0, 0, 0.5)), .01);
    IPRAssertPixel(output, 20, 12, (simd_make_float4(0.5, 0, 0, 0.5)), .01);
    IPRAssertPixel(output, 48, 12, (simd_make_float4(0.75, 0, 0, 0.75)), .01);
    IPRAssertPixel(output, 60, 12, IPRRed, .01);
    mask.compositingMode = IPRCompositingModeSourceOver;
    [harness render];
    IPRAssertPixel(output, 20, 12, (simd_make_float4(0.5, 0, 0.5, 1)), .01);
    mask.compositingMode = IPRCompositingModeDestinationOut;
    [harness render];
    IPRAssertPixel(output, 20, 12, (simd_make_float4(0.5, 0, 0, 0.5)), .01);
}

// Destination-out and source-over entries under a rounded clip in an isolated group: every
// compositing mode's variants write the bytes of its general composite.
- (void)testCompositeVariantsAreByteIdenticalForEveryCompositingMode {
    IPR_REQUIRE_METAL();
    IPRLayer *root = colorLayer(CGRectMake(0, 0, 160, 120), simd_make_float4(0.2, 0.3, 0.4, 1));
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(6.5, 4.25, 148, 110);
    group.cornerRadius = 12;
    group.clipToBounds = YES;
    group.isolatesCompositing = YES;
    [group addSublayer:colorLayer(CGRectMake(-4, -4, 156, 118), simd_make_float4(0.9, 0.6, 0.1, 1))];
    IPRLayer *eraser = colorLayer(CGRectMake(20.3, 18.6, 100, 80), simd_make_float4(0, 0, 0, 0.75));
    eraser.compositingMode = IPRCompositingModeDestinationOut;
    [group addSublayer:eraser];
    [group addSublayer:colorLayer(CGRectMake(60.25, 40.5, 30, 30), simd_make_float4(0, 0.5, 0.5, 0.5))];
    [root addSublayer:group];
    for (NSNumber *format in @[@(MTLPixelFormatBGRA8Unorm), @(MTLPixelFormatRGBA16Float)]) {
        for (NSNumber *scale in @[@1, @2, @3]) {
            const auto raw = IPRCompareCompositeVariants(root, scale.doubleValue, (MTLPixelFormat)format.unsignedIntegerValue);
            XCTAssertTrue(raw.equal(), @"format %@ scale %@: %zu differing pixels, first at (%zu, %zu)", format, scale,
                raw.differingPixels, raw.firstX, raw.firstY);
        }
    }
}

// A sublayer's blend stays inside its superlayer, which draws as a group while it allows group
// blending; without it the blend erases
// the target beneath the superlayer, unless the superlayer isolates its compositing.
- (void)testGroupBlendingAndIsolationLimitErasureAndCanBeChangedAfterRendering {
    IPR_REQUIRE_METAL();
    IPRLayer *root = colorLayer(CGRectMake(0, 0, 64, 32), IPRRed);
    IPRLayer *group = [IPRLayer new];
    group.frame = root.bounds;
    [group addSublayer:colorLayer(CGRectMake(4, 4, 40, 24), IPRBlue)];
    IPRLayer *mask = colorLayer(CGRectMake(16, 4, 40, 24), IPRRed);
    mask.compositingMode = IPRCompositingModeDestinationOut;
    [group addSublayer:mask];
    [root addSublayer:group];
    XCTAssertTrue(group.allowsGroupBlending);
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *output = [harness render];
    IPRAssertPixel(output, 8, 12, IPRBlue, .01);
    IPRAssertPixel(output, 24, 12, IPRRed, .01);
    IPRAssertPixel(output, 48, 12, IPRRed, .01);
    group.allowsGroupBlending = NO;
    [harness render];
    IPRAssertPixel(output, 8, 12, IPRBlue, .01);
    IPRAssertPixel(output, 24, 12, IPRClear, .01);
    IPRAssertPixel(output, 48, 12, IPRClear, .01);
    group.isolatesCompositing = YES;
    [harness render];
    IPRAssertPixel(output, 24, 12, IPRRed, .01);
    IPRAssertPixel(output, 48, 12, IPRRed, .01);
    group.isolatesCompositing = NO;
    [harness render];
    IPRAssertPixel(output, 24, 12, IPRClear, .01);
    group.allowsGroupBlending = YES;
    [harness render];
    IPRAssertPixel(output, 24, 12, IPRRed, .01);
    IPRAssertPixel(output, 48, 12, IPRRed, .01);
}

- (void)testAncestorClipRestrictsErasureWithoutGroupBlending {
    IPR_REQUIRE_METAL();
    IPRLayer *root = colorLayer(CGRectMake(0, 0, 64, 32), IPRRed);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(16, 4, 16, 24);
    group.clipToBounds = YES;
    group.allowsGroupBlending = NO;
    IPRLayer *mask = colorLayer(CGRectMake(-8, 0, 40, 24), IPRBlue);
    mask.compositingMode = IPRCompositingModeDestinationOut;
    [group addSublayer:mask];
    [root addSublayer:group];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1.5];
    IPRTestOutput *output = [harness render];
    IPRAssertPixel(output, 18, 18, IPRRed, .01);
    IPRAssertPixel(output, 36, 18, IPRClear, .01);
    IPRAssertPixel(output, 54, 18, IPRRed, .01);
    // With group blending the eraser reaches only what its superlayer draws: nothing here.
    group.allowsGroupBlending = YES;
    [harness render];
    IPRAssertPixel(output, 36, 18, IPRRed, .01);
}

- (void)testBackdropInsideIsolationCapturesLocalEarlierSiblings {
    IPR_REQUIRE_METAL();
    IPRLayer *root = colorLayer(CGRectMake(0, 0, 64, 32), IPRRed);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(8, 4, 48, 24);
    group.isolatesCompositing = YES;
    [group addSublayer:colorLayer(CGRectMake(0, 0, 24, 24), IPRBlue)];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = group.bounds;
    IPRMultiplyColorFilter *filter = [IPRMultiplyColorFilter new];
    filter.color = IPRColorMake(.5, .5, .5, 1);
    backdrop.filters = @[filter];
    [group addSublayer:backdrop];
    [root addSublayer:group];
    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(output, 16, 12, (simd_make_float4(0, 0, .5, 1)), .01);
    IPRAssertPixel(output, 40, 12, IPRRed, .01);
}

- (void)testBackdropDestinationOutWithoutFilters {
    IPR_REQUIRE_METAL();
    IPRLayer *root = colorLayer(CGRectMake(0, 0, 32, 32), IPRRed);
    IPRBackdropLayer *mask = [IPRBackdropLayer new];
    mask.frame = CGRectMake(8, 8, 16, 16);
    mask.compositingMode = IPRCompositingModeDestinationOut;
    mask.opacity = .5;
    [root addSublayer:mask];
    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(output, 16, 16, (simd_make_float4(.5, 0, 0, .5)), .01);
    IPRAssertPixel(output, 4, 4, IPRRed, .01);
}

- (void)testFilteredProjectedPortalCompositesAsAnEraser {
    IPR_REQUIRE_METAL();
    IPRLayer *source = colorLayer(CGRectMake(100, 100, 16, 16), IPRBlue);
    IPRLayer *root = colorLayer(CGRectMake(0, 0, 64, 32), IPRRed);
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(16, 8, 16, 16);
    portal.sourceLayer = source;
    portal.filters = @[[IPRIdentityFilter new]];
    portal.transform = CATransform3DMakeTranslation(8, 0, 0);
    portal.compositingMode = IPRCompositingModeDestinationOut;
    [root addSublayer:portal];
    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(output, 28, 16, IPRClear, .01);
    IPRAssertPixel(output, 20, 16, IPRRed, .01);
    IPRAssertPixel(output, 44, 16, IPRRed, .01);
}

- (void)testIsolatedConsumerWaitsForExternalBackdropOutput {
    IPR_REQUIRE_METAL();
    IPRLayer *root = colorLayer(CGRectMake(0, 0, 64, 32), IPRRed);
    IPRBackdropLayer *source = [IPRBackdropLayer new];
    source.frame = CGRectMake(0, 0, 16, 16);
    IPRMultiplyColorFilter *filter = [IPRMultiplyColorFilter new];
    filter.color = IPRColorMake(.5, .5, .5, 1);
    source.filters = @[filter];
    [root addSublayer:source];
    IPRLayerOutput *reference = [[IPRLayerOutput alloc] initWithSourceLayer:source updateMode:IPRLayerOutputUpdateModeLive];
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(32, 0, 32, 32);
    group.isolatesCompositing = YES;
    IPRLayer *copy = [IPRLayer new];
    copy.frame = CGRectMake(0, 0, 16, 16);
    copy.isolatesCompositing = YES;
    copy.content = [[IPRLayerOutputContent alloc] initWithOutput:reference];
    [group addSublayer:copy];
    IPRBackdropLayer *local = [IPRBackdropLayer new];
    local.frame = CGRectMake(0, 0, 32, 32);
    local.filters = @[filter];
    [group addSublayer:local];
    [root addSublayer:group];
    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(output, 8, 8, (simd_make_float4(.5, 0, 0, 1)), .01);
    IPRAssertPixel(output, 40, 8, (simd_make_float4(.25, 0, 0, 1)), .01);
    IPRAssertPixel(output, 56, 8, IPRRed, .01);
}

@end
