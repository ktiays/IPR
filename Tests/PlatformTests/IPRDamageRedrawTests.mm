//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRColorMatrixFilter.h"
#include "Rendering/FrameMetrics.h"
#include <array>

/// Damage redraw verification on Metal: a frame that redraws only its damage into the retained frame target
/// matches a full redraw of the same tree byte for byte. The scene: a white root
/// whose left half is red, a blurred group, a backdrop that maps red to blue, a translucent group, and a small
/// translucent marker drawn last, moved away from the backdrop, over the blurred group and over the backdrop
/// (which captures again).

@interface IPRDamageRedrawTests : XCTestCase
@end

@implementation IPRDamageRedrawTests

static IPRLayer *damageSolid(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

static IPRLayer *damageScene(CGPoint marker, IPRLayer *__autoreleasing *markerLayer) {
    IPRLayer *root = damageSolid(CGRectMake(0, 0, 64, 64), IPRWhite);
    [root addSublayer:damageSolid(CGRectMake(0, 0, 32, 64), IPRRed)];
    IPRLayer *blurred = damageSolid(CGRectMake(36, 4, 20, 20), simd_make_float4(0, 0.6f, 0, 1));
    [blurred addSublayer:damageSolid(CGRectMake(4, 4, 8, 8), IPRBlue)];
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 3;
    blurred.filters = @[blur];
    [root addSublayer:blurred];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(20, 36, 24, 20);
    IPRColorMatrixFilter *redToBlue = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = 0;
    matrix.m31 = 1;
    redToBlue.colorMatrix = matrix;
    backdrop.filters = @[redToBlue];
    [root addSublayer:backdrop];
    IPRLayer *group = damageSolid(CGRectMake(4, 40, 12, 12), simd_make_float4(1, 1, 0, 1));
    [group addSublayer:damageSolid(CGRectMake(4, 4, 12, 12), simd_make_float4(0, 1, 1, 1))];
    group.opacity = 0.5;
    [root addSublayer:group];
    IPRLayer *pointer = damageSolid(CGRectMake(marker.x, marker.y, 6, 6), simd_make_float4(0.2f, 0.2f, 0.2f, 0.6f));
    pointer.cornerRadius = 3;
    [root addSublayer:pointer];
    if (markerLayer) {
        *markerLayer = pointer;
    }
    return root;
}

- (void)testDamageRedrawMatchesFullRedraw {
    IPR_REQUIRE_METAL();
    const std::array<CGPoint, 4> path{CGPointMake(50, 50), CGPointMake(54, 30), CGPointMake(40, 12), CGPointMake(28, 44)};
    IPRLayer *marker = nil;
    IPRLayer *root = damageScene(path[0], &marker);
    IPRTestHarness *incremental = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [incremental.renderer _setRecordsFrameMetrics:YES];
    [incremental render];
    for (size_t step = 1; step < path.size(); ++step) {
        marker.position = CGPointMake(path[step].x + 3, path[step].y + 3);
        // A layer change asks for a frame; `-[IPRTestHarness render]` would ask for a whole one.
        [incremental.renderer renderIfNeeded];
        NSData *redrawn = [[incremental.output readback] copy];
        const ipr::FrameMetrics metrics = [incremental.renderer _lastFrameMetrics];
        XCTAssertLessThan(metrics.damageDrawnPixels, 64u * 64u, @"step %zu redraws only its damage", step);
        if (step < 3) {
            // Over the backdrop, the group's capture region joins the drawn region and every layer reaches it.
            XCTAssertGreaterThan(metrics.culledLayers, 0u, @"step %zu culls layers outside its damage", step);
        }
        IPRTestHarness *whole = [IPRTestHarness harnessWithLayer:damageScene(path[step], nullptr) renderScale:1];
        NSData *expected = [[whole render] readback];
        XCTAssertEqualObjects(redrawn, expected, @"step %zu matches a full redraw", step);
    }
}

@end
