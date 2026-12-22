//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <XCTest/XCTest.h>
#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRBlurFilter.h"
#include "Metal/LayerRenderer.h"

namespace {

IPRLayer *solid(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

} // namespace

@interface IPRSurfaceIdentityTests : XCTestCase
@end

@implementation IPRSurfaceIdentityTests

namespace {

IPRLayer *scene(IPRLayer **translucentOut) {
    IPRLayer *root = solid(CGRectMake(0, 0, 128, 128), IPRWhite);
    IPRLayer *blurred = [IPRLayer new];
    blurred.frame = CGRectMake(16, 16, 64, 64);
    [blurred addSublayer:solid(CGRectMake(0, 0, 32, 32), IPRRed)];
    [blurred addSublayer:solid(CGRectMake(24, 24, 32, 32), IPRBlue)];
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 3;
    blurred.filters = @[ blur ];
    [root addSublayer:blurred];
    IPRLayer *translucent = [IPRLayer new];
    translucent.frame = CGRectMake(64, 64, 48, 48);
    translucent.opacity = 0.5;
    [translucent addSublayer:solid(CGRectMake(0, 0, 32, 32), IPRGreen)];
    [translucent addSublayer:solid(CGRectMake(16, 16, 32, 32), IPRRed)];
    [root addSublayer:translucent];
    *translucentOut = translucent;
    return root;
}

} // namespace

// Frames that acquire pooled surfaces (a blurred group and a translucent group) hold their identities
// only while something refers to them: without a cache no frame surface survives the frame. The
// atlases the renderer keeps across frames are external surfaces and stay live.
- (void)testFrameSurfacesEndWithTheirFrame {
    IPR_REQUIRE_METAL();
    IPRLayer *translucent = nil;
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:scene(&translucent) renderScale:1];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness.renderer _setRecordsFrameMetrics:YES];
    auto &registry = [harness.renderer _cppRenderer].surfaceTable().registry();
    for (int frame = 0; frame < 8; ++frame) {
        translucent.opacity = frame % 2 ? 0.4 : 0.6;
        [harness render];
        XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].poolAcquisitions, 0u);
        XCTAssertEqual(registry.liveCount(ipr::rendering::SurfaceLifetime::frame), 0u, @"frame %d", frame);
        XCTAssertEqual(registry.liveCount(ipr::rendering::SurfaceLifetime::persistent), 0u, @"frame %d", frame);
    }
}

// A raster cache entry takes its surface out of the pool: the surface becomes persistent and stays
// live, and no frame surface outlives its frame.
- (void)testCachedRasterSurfacesArePersistent {
    IPR_REQUIRE_METAL();
    IPRLayer *translucent = nil;
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:scene(&translucent) renderScale:1];
    [harness.renderer _setRasterCacheEnabled:YES];
    auto &registry = [harness.renderer _cppRenderer].surfaceTable().registry();
    for (int frame = 0; frame < 4; ++frame) {
        [harness render];
    }
    XCTAssertGreaterThan(registry.liveCount(ipr::rendering::SurfaceLifetime::persistent), 0u);
    XCTAssertEqual(registry.liveCount(ipr::rendering::SurfaceLifetime::frame), 0u);
}

@end
