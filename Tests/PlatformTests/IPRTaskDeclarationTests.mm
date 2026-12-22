//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#include <array>
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRColorMatrixFilter.h"
#import "include/IPRGlassBackgroundFilter.h"
#import "include/IPRPath.h"
#import "include/IPRPortalLayer.h"
#import "include/IPRSDFLayer.h"
#import "include/IPRShapeLayer.h"
#include "Metal/LayerRenderer.h"

/// Every recorded operation declares each texture its encoders read or write: backends that track
/// resource state (Vulkan, WebGPU) derive their barriers from the declarations, so an undeclared
/// access would be a missing barrier there. The renderer's audit compares what the encoders touch
/// with what each operation declared, over scenes that reach every kind of operation the renderer records.
@interface IPRTaskDeclarationTests : XCTestCase
@end

namespace {

IPRLayer *solidLayer(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

IPRLayer *checkerboard(CGRect frame) {
    IPRLayer *root = solidLayer(frame, IPRWhite);
    for (int index = 0; index < 16; ++index) {
        [root addSublayer:solidLayer(CGRectMake((index % 4) * 40, (index / 4) * 40, 30, 30), index % 2 ? IPRRed : IPRBlue)];
    }
    return root;
}

} // namespace

@implementation IPRTaskDeclarationTests {
    /// The last scene's filter applications, those with an output, and content rasterizations.
    std::array<uint64_t, 3> lastRecorderCounts_;
}

/// Renders `root` for `frames` frames with the audit on, calling `change` between frames, and asserts
/// that operations were audited and none touched an undeclared texture.
- (void)assertDeclarationsCompleteForLayer:(IPRLayer *)root
                                    frames:(int)frames
                                    change:(void (^_Nullable)(int frame))change
                                     scene:(NSString *)scene {
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    ipr::metal::LayerRenderer &renderer = [harness.renderer _cppRenderer];
    renderer.setAuditsTaskDeclarations(true);
    for (int frame = 0; frame < frames; ++frame) {
        if (change && frame > 0) {
            change(frame);
        }
        [harness render];
    }
    XCTAssertGreaterThan(renderer.auditedTaskCount(), 0u, @"%@: no operation was audited", scene);
    XCTAssertEqual(renderer.undeclaredTaskAccessCount(), 0u, @"%@", scene);
    XCTAssertEqual(renderer.taskRecorder().invalidBlitStepCount(), 0u, @"%@", scene);
    // Every draw operation's steps match its draws, and the composite draws are Core runs.
    XCTAssertEqual(renderer.taskRecorder().invalidDrawStepCount(), 0u, @"%@", scene);
    XCTAssertGreaterThan(renderer.taskRecorder().compositeRunCount(), 0u, @"%@: no composite run", scene);
    // Every access is covered by a transition of the Core schedule in its pass: a backend that
    // turns transitions into barriers misses none.
    XCTAssertGreaterThan(renderer.taskRecorder().auditedAccessCount(), 0u, @"%@", scene);
    XCTAssertEqual(renderer.taskRecorder().uncoveredAccessCount(), 0u, @"%@", scene);
    const auto &schedule = renderer.taskRecorder().lastSchedule();
    XCTAssertGreaterThan(schedule.passes, 0u, @"%@", scene);
    XCTAssertTrue(schedule.presents, @"%@", scene);
    fprintf(stderr, "IPR_SCHEDULE scene=%s passes=%zu transitions=%zu dependencies=%zu resources=%zu segments=%zu\n",
        scene.UTF8String, schedule.passes, schedule.transitions, schedule.dependencies, schedule.resources, schedule.segments);
    lastRecorderCounts_ = {renderer.taskRecorder().filterApplicationCount(),
        renderer.taskRecorder().filterApplicationOutputCount(), renderer.taskRecorder().contentRasterizationCount()};
}

- (void)testPlainAndGroupOpacityScenesDeclareEveryAccess {
    IPR_REQUIRE_METAL();
    [self assertDeclarationsCompleteForLayer:checkerboard(CGRectMake(0, 0, 160, 160)) frames:2 change:nil scene:@"plain"];
    // The checkerboard's raster reaches its atlas slot through one content rasterization.
    XCTAssertGreaterThan(lastRecorderCounts_[2], 0u);
    IPRLayer *root = solidLayer(CGRectMake(0, 0, 160, 160), IPRWhite);
    IPRLayer *group = checkerboard(CGRectMake(10, 10, 140, 140));
    group.opacity = 0.5;
    [root addSublayer:group];
    [self assertDeclarationsCompleteForLayer:root frames:3 change:^(int frame) {
        group.opacity = frame % 2 ? 0.25 : 0.75;
    } scene:@"group opacity"];
    // Uniformly filled shapes draw as solid fills, which bind the renderer's transparent texture.
    IPRLayer *fills = solidLayer(CGRectMake(0, 0, 160, 160), IPRWhite);
    for (int index = 0; index < 4; ++index) {
        IPRShapeLayer *shape = [IPRShapeLayer new];
        shape.frame = CGRectMake(10 + index * 35, 10 + index * 20, 50, 40);
        shape.path = [IPRPath pathWithRect:CGRectMake(0, 0, 50, 40)];
        shape.fillColor = IPRTestColor(simd_make_float4(0.2f * index, 0.4f, 0.8f, 0.7f));
        [fills addSublayer:shape];
    }
    [self assertDeclarationsCompleteForLayer:fills frames:2 change:nil scene:@"solid fills"];
}

- (void)testFilterScenesDeclareEveryAccess {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solidLayer(CGRectMake(0, 0, 200, 200), IPRWhite);
    IPRLayer *blurred = checkerboard(CGRectMake(0, 0, 100, 100));
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 6;
    blurred.filters = @[blur];
    [root addSublayer:blurred];
    IPRLayer *tinted = checkerboard(CGRectMake(100, 0, 100, 100));
    IPRColorMatrixFilter *tint = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m15 = 0.25;
    tint.colorMatrix = matrix;
    tinted.filters = @[tint];
    [root addSublayer:tinted];
    IPRLayer *shadowed = solidLayer(CGRectMake(40, 120, 60, 60), IPRRed);
    IPRBlurFilter *shadowedBlur = [IPRBlurFilter new];
    shadowedBlur.radius = 8;
    shadowed.filters = @[shadowedBlur];
    // An image shadow (no path) blurs the layer's result after its filters.
    shadowed.shadowRadius = 8;
    shadowed.shadowOpacity = 1;
    [root addSublayer:shadowed];
    [self assertDeclarationsCompleteForLayer:root frames:2 change:nil scene:@"filters"];
    // Each filter's operations are one filter application with its output.
    XCTAssertGreaterThanOrEqual(lastRecorderCounts_[0], 2u);
    XCTAssertGreaterThanOrEqual(lastRecorderCounts_[1], 2u);
}

- (void)testBackdropGroupWithRetentionDeclaresEveryAccess {
    IPR_REQUIRE_METAL();
    IPRLayer *root = checkerboard(CGRectMake(0, 0, 160, 160));
    IPRLayer *sibling = solidLayer(CGRectMake(140, 140, 16, 16), IPRGreen);
    [root addSublayer:sibling];
    for (int index = 0; index < 2; ++index) {
        IPRBackdropLayer *panel = [IPRBackdropLayer new];
        panel.frame = CGRectMake(10 + index * 70, 20, 60, 60);
        panel.groupName = @"panels";
        IPRBlurFilter *blur = [IPRBlurFilter new];
        blur.radius = 8;
        panel.filters = @[blur];
        [root addSublayer:panel];
    }
    IPRBackdropLayer *glass = [IPRBackdropLayer new];
    glass.frame = CGRectMake(30, 90, 100, 50);
    glass.filters = @[[IPRGlassBackgroundFilter new]];
    [root addSublayer:glass];
    // The later frames change a sibling outside the panels, so their buffers are kept.
    [self assertDeclarationsCompleteForLayer:root frames:4 change:^(int frame) {
        sibling.opacity = frame % 2 ? 0.5 : 1;
    } scene:@"backdrop group"];
}

- (void)testProjectionAndCornerMaskScenesDeclareEveryAccess {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solidLayer(CGRectMake(0, 0, 200, 200), IPRWhite);
    IPRLayer *projected = checkerboard(CGRectMake(20, 20, 160, 160));
    CATransform3D perspective = CATransform3DIdentity;
    perspective.m34 = -1.0 / 300;
    projected.transform = CATransform3DRotate(perspective, 0.4, 0, 1, 0);
    [root addSublayer:projected];
    [self assertDeclarationsCompleteForLayer:root frames:2 change:nil scene:@"projection"];

    IPRLayer *clipRoot = solidLayer(CGRectMake(0, 0, 160, 160), IPRWhite);
    IPRLayer *container = solidLayer(CGRectMake(20, 20, 120, 120), IPRBlue);
    container.cornerRadius = 24;
    container.clipToBounds = YES;
    for (int index = 0; index < 4; ++index) {
        IPRLayer *child = solidLayer(CGRectMake(index * 25 - 10, index * 25 - 10, 60, 60), index % 2 ? IPRRed : IPRGreen);
        child.opacity = 0.8;
        [container addSublayer:child];
    }
    [clipRoot addSublayer:container];
    [self assertDeclarationsCompleteForLayer:clipRoot frames:2 change:nil scene:@"corner mask"];
}

- (void)testFieldAndPortalScenesDeclareEveryAccess {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solidLayer(CGRectMake(0, 0, 200, 200), IPRWhite);
    IPRSDFLayer *field = [IPRSDFLayer new];
    field.frame = CGRectMake(20, 20, 160, 100);
    field.smoothness = 20;
    IPRSDFElementLayer *moving = nil;
    for (int index = 0; index < 4; ++index) {
        moving = IPRMakeSDFCircle(CGPointMake(30 + index * 30, 50), 24);
        [field addSublayer:moving];
    }
    [root addSublayer:field];
    IPRLayer *source = checkerboard(CGRectMake(0, 130, 100, 60));
    [root addSublayer:source];
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(100, 130, 100, 60);
    portal.sourceLayer = source;
    [root addSublayer:portal];
    const CGPoint position = moving.position;
    [self assertDeclarationsCompleteForLayer:root frames:3 change:^(int frame) {
        moving.position = CGPointMake(position.x + frame, position.y);
    } scene:@"field and portal"];
}

@end
