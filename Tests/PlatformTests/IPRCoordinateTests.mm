//
//  Created by ktiays on 2026/9/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
@interface IPRCoordinateTests : XCTestCase
@end

@implementation IPRCoordinateTests

// (b) Reported bug: a sublayer overflowing its parent's bounds top-left, with and without an
// offscreen (filtered) pass. Nothing may shift.
- (void)_runOverflowTestWithFilter:(BOOL)useFilter {
    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 100, 100);

    IPRLayer *L = [[IPRLayer alloc] init];
    L.frame = CGRectMake(40, 40, 20, 20);
    L.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(20, 20) color:IPRGreen];
    if (useFilter) {
        L.filters = @[ [[IPRIdentityFilter alloc] init] ];
    }
    [root addSublayer:L];

    IPRLayer *child = [[IPRLayer alloc] init];
    child.frame = CGRectMake(-30, -30, 10, 10);
    child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(10, 10) color:IPRRed];
    [L addSublayer:child];

    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1.0];
    IPRTestOutput *output = [harness render];

    // Child occupies (10,10)-(20,20) in root space.
    IPRAssertPixel(output, 10, 10, IPRRed, 0.01f);
    IPRAssertPixel(output, 19, 19, IPRRed, 0.01f);
    IPRAssertPixel(output, 9, 9, IPRClear, 0.01f);
    IPRAssertPixel(output, 20, 20, IPRClear, 0.01f);
    // L's own content occupies (40,40)-(60,60).
    IPRAssertPixel(output, 40, 40, IPRGreen, 0.01f);
    IPRAssertPixel(output, 59, 59, IPRGreen, 0.01f);
    IPRAssertPixel(output, 39, 39, IPRClear, 0.01f);
    IPRAssertPixel(output, 60, 60, IPRClear, 0.01f);
}

- (void)testOverflowingSublayerWithAndWithoutFilter {
    IPR_REQUIRE_METAL();
    [self _runOverflowTestWithFilter:NO];
    [self _runOverflowTestWithFilter:YES];
}

// (c) Pool bucketing: an offscreen layer whose size does not match a pool bucket must not be
// scaled by the padding.
- (void)testOffscreenLayerAtNonBucketSize {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 320, 240);

    IPRLayer *L = [[IPRLayer alloc] init];
    L.frame = CGRectMake(0, 0, 300, 200);
    L.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(300, 200) color:IPRBlue];
    L.filters = @[ [[IPRIdentityFilter alloc] init] ];
    [root addSublayer:L];

    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1.0] render];
    IPRAssertPixel(output, 0, 0, IPRBlue, 0.01f);
    IPRAssertPixel(output, 299, 199, IPRBlue, 0.01f);
    IPRAssertPixel(output, 300, 199, IPRClear, 0.01f);
    IPRAssertPixel(output, 299, 200, IPRClear, 0.01f);
}

- (void)testOpacityAppliedOnceAtRootAndOffscreenGroup {
    IPR_REQUIRE_METAL();
    for (BOOL offscreen : {NO, YES}) {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 32, 32);
        IPRLayer *target = root;
        if (offscreen) {
            target = [IPRLayer new]; target.frame = root.frame;
            target.filters = @[ [IPRIdentityFilter new] ]; [root addSublayer:target];
            IPRLayer *child = [IPRLayer new]; child.frame = target.frame;
            child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:IPRWhite];
            [target addSublayer:child];
        } else {
            target.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:IPRWhite];
        }
        target.opacity = 0.5;
        IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        IPRAssertPixel(output, 16, 16, simd_make_float4(.5, .5, .5, .5), 1.5f / 255);
    }
}

@end
