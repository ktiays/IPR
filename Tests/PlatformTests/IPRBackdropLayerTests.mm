//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <XCTest/XCTest.h>
#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRBlurFilter.h"

@interface IPRBackdropLayerTests : XCTestCase
@end

@implementation IPRBackdropLayerTests

- (void)testDefaultPropertyValues {
    IPRBackdropLayer *layer = [IPRBackdropLayer new];
    XCTAssertTrue(layer.enabled);
    XCTAssertNil(layer.groupName);
    XCTAssertEqualObjects(layer.groupNamespace, IPRBackdropGroupNamespaceOwningContext);
    XCTAssertTrue(CGRectEqualToRect(layer.backdropRect, CGRectZero));
    XCTAssertEqual(layer.marginWidth, 0);
    XCTAssertEqual(layer.scale, 1);
    XCTAssertEqual(layer.zoom, 0);
    XCTAssertEqual(layer.updateRate, 0);
    XCTAssertFalse(layer.tracksLuma);
    XCTAssertEqual(layer.lumaUpdateRate, 0.25);
    XCTAssertTrue(CGRectEqualToRect(layer.lumaSubrect, CGRectZero));
    XCTAssertNil(layer.lumaChangedHandler);
    XCTAssertFalse(
        layer.captureOnly || layer.allowsInPlaceFiltering || layer.reducesCaptureBitDepth ||
        layer.ignoresScreenClip || layer.preallocatesScreenArea || layer.disableFilterCache ||
        layer.inverseMeshed || layer.sourceSublayerDefinesBounds
    );
}

- (void)testNamespacesAndFlagsRoundTrip {
    IPRBackdropLayer *layer = [IPRBackdropLayer new];
    layer.groupNamespace = IPRBackdropGroupNamespaceGlobal;
    XCTAssertEqualObjects(layer.groupNamespace, IPRBackdropGroupNamespaceGlobal);
    layer.groupNamespace = IPRBackdropGroupNamespaceHostingNamespacedContext;
    XCTAssertEqualObjects(layer.groupNamespace, IPRBackdropGroupNamespaceHostingNamespacedContext);
    // Any unrecognized string falls back to the owning-context namespace.
    layer.groupNamespace = @"other";
    XCTAssertEqualObjects(layer.groupNamespace, IPRBackdropGroupNamespaceOwningContext);
    layer.captureOnly = YES;
    layer.allowsInPlaceFiltering = YES;
    layer.backdropRect = CGRectMake(1, 2, 3, 4);
    layer.updateRate = 0.25;
    XCTAssertTrue(layer.captureOnly && layer.allowsInPlaceFiltering);
    XCTAssertTrue(CGRectEqualToRect(layer.backdropRect, CGRectMake(1, 2, 3, 4)));
    XCTAssertEqual(layer.updateRate, 0.25);
    layer.enabled = NO;
    XCTAssertFalse(layer.enabled);
}

- (void)testTracksLumaMeasuresUnfilteredBackdropAndSubrectOnMetal {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);

    IPRLayer *leftDark = [IPRLayer new];
    leftDark.frame = CGRectMake(0, 0, 32, 64);
    leftDark.content = [[IPRSolidColorContent alloc] initWithPixelSize:leftDark.frame.size color:simd_make_float4(0, 0, 0, 1)];
    [root addSublayer:leftDark];

    IPRLayer *rightLight = [IPRLayer new];
    rightLight.frame = CGRectMake(32, 0, 32, 64);
    rightLight.content = [[IPRSolidColorContent alloc] initWithPixelSize:rightLight.frame.size color:simd_make_float4(1, 1, 1, 1)];
    [root addSublayer:rightLight];

    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(0, 0, 64, 64);
    backdrop.tracksLuma = YES;
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 12;
    backdrop.filters = @[blur];

    __block double measuredLuma = -1.0;
    __block int callbackCount = 0;
    backdrop.lumaChangedHandler = ^(CGFloat luma) {
        measuredLuma = luma;
        callbackCount += 1;
    };
    [root addSublayer:backdrop];

    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness render];
    XCTAssertEqual(callbackCount, 1);
    XCTAssertEqualWithAccuracy(measuredLuma, 0.5, 0.02);

    // Restricting `lumaSubrect` to the bright right half reports ~1.0; restricting to the dark left half reports ~0.0.
    backdrop.lumaSubrect = CGRectMake(40, 8, 16, 48);
    [harness render];
    XCTAssertEqual(callbackCount, 2);
    XCTAssertEqualWithAccuracy(measuredLuma, 1.0, 0.02);

    backdrop.lumaSubrect = CGRectMake(8, 8, 16, 48);
    [harness render];
    XCTAssertEqual(callbackCount, 3);
    XCTAssertEqualWithAccuracy(measuredLuma, 0.0, 0.02);

    // `enabled = NO` with `tracksLuma = YES` still measures luma while leaving background pixels untouched.
    backdrop.enabled = NO;
    backdrop.lumaSubrect = CGRectMake(40, 8, 16, 48);
    IPRTestOutput *out = [harness render];
    XCTAssertEqual(callbackCount, 4);
    XCTAssertEqualWithAccuracy(measuredLuma, 1.0, 0.02);
    IPRAssertPixel(out, 31, 32, simd_make_float4(0, 0, 0, 1), 0.01f);
    IPRAssertPixel(out, 32, 32, simd_make_float4(1, 1, 1, 1), 0.01f);
}

@end
