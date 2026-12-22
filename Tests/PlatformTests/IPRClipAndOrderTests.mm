//
//  Created by ktiays on 2026/9/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#include "Rendering/CompositeBatcher.h"

@interface IPRClipAndOrderTests : XCTestCase
@end

@implementation IPRClipAndOrderTests

- (void)testBatchRetainsCppResultUntilReset {
    ipr::rendering::CompositeBatcher batcher;
    std::weak_ptr<ipr::rendering::RenderContent> retained;
    {
        auto item = std::make_shared<ipr::rendering::RenderContent>();
        item->frame = {0, 0, 4, 4};
        item->opacity = 0.75;
        retained = item;
        batcher.append(item);
    }
    XCTAssertFalse(retained.expired());
    XCTAssertEqual(batcher.batches().front().items.front()->opacity, 0.75);
    batcher.reset();
    XCTAssertTrue(retained.expired());
}

// (e) clipToBounds crops an overflowing child, with and without an offscreen pass.
- (void)_runClipTestWithFilter:(BOOL)useFilter {
    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 64, 64);

    IPRLayer *L = [[IPRLayer alloc] init];
    L.frame = CGRectMake(16, 16, 32, 32);
    L.clipToBounds = YES;
    if (useFilter) {
        L.filters = @[ [[IPRIdentityFilter alloc] init] ];
    }
    [root addSublayer:L];

    IPRLayer *child = [[IPRLayer alloc] init];
    child.frame = CGRectMake(-16, -16, 64, 64);   // overflows on every side
    child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(64, 64) color:IPRRed];
    [L addSublayer:child];

    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(output, 16, 16, IPRRed, 0.02f);
    IPRAssertPixel(output, 47, 47, IPRRed, 0.02f);
    IPRAssertPixel(output, 15, 16, IPRClear, 0.02f);
    IPRAssertPixel(output, 16, 15, IPRClear, 0.02f);
    IPRAssertPixel(output, 48, 47, IPRClear, 0.02f);
    IPRAssertPixel(output, 47, 48, IPRClear, 0.02f);
}

// Clip omission and splits under rectangular and rounded clips at fractional placements write
// the bytes of the general composite, in every target format, with painter's order intact.
- (void)testClipOmissionAndSplitsAreByteIdenticalToTheGeneralComposite {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 180, 150);
    IPRLayer *rectangular = [IPRLayer new];
    rectangular.frame = CGRectMake(4.3, 6.6, 110.2, 90.4);
    rectangular.clipToBounds = YES;
    for (int index = 0; index < 4; ++index) {
        IPRLayer *child = [IPRLayer new];
        child.frame = CGRectMake(-6.5 + index * 30.25, 10.75 + index * 12.5, 48.3, 40.1);
        child.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(97, 81)
                                                              topLeft:IPRRed topRight:IPRGreen
                                                           bottomLeft:IPRBlue bottomRight:IPRWhite];
        child.opacity = index == 2 ? 0.7 : 1;
        [rectangular addSublayer:child];
    }
    [root addSublayer:rectangular];
    IPRLayer *rounded = [IPRLayer new];
    rounded.frame = CGRectMake(100.5, 60.25, 76, 86);
    rounded.cornerRadius = 11;
    rounded.clipToBounds = YES;
    IPRLayer *inside = [IPRLayer new];
    inside.frame = CGRectMake(-3.25, -2.5, 82, 91);
    inside.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(164, 182)
                                                           topLeft:IPRWhite topRight:IPRBlue
                                                        bottomLeft:IPRGreen bottomRight:IPRRed];
    [rounded addSublayer:inside];
    [root addSublayer:rounded];
    for (NSNumber *format in @[@(MTLPixelFormatBGRA8Unorm), @(MTLPixelFormatRGBA16Float), @(MTLPixelFormatRGBA16Unorm)]) {
        for (NSNumber *scale in @[@1, @2, @3]) {
            uint64_t omitted = 0;
            uint64_t split = 0;
            const auto raw = IPRCompareCompositeVariants(root, scale.doubleValue, (MTLPixelFormat)format.unsignedIntegerValue,
                &omitted, &split);
            XCTAssertTrue(raw.equal(), @"format %@ scale %@: %zu differing pixels, first at (%zu, %zu)", format, scale,
                raw.differingPixels, raw.firstX, raw.firstY);
            // Rectangular clips are applied to the geometry; at scale 1 the rounded clip's
            // interior is below the split threshold.
            if (scale.doubleValue >= 2) {
                XCTAssertGreaterThan(omitted, 0u, @"scale %@", scale);
                XCTAssertGreaterThan(split, 0u, @"scale %@", scale);
            }
        }
    }
}

- (void)testClipToBoundsWithAndWithoutFilter {
    IPR_REQUIRE_METAL();
    [self _runClipTestWithFilter:NO];
    [self _runClipTestWithFilter:YES];
}

// (e) Fractional bounds: width 20.2 → column 20 stays clear, column 19 is filled, with and
// without an offscreen pass, and with a child ending exactly at 20.2.
- (void)_runFractionalClipWithFilter:(BOOL)useFilter childWidth:(CGFloat)childWidth {
    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 32, 32);

    IPRLayer *L = [[IPRLayer alloc] init];
    L.frame = CGRectMake(0, 0, 20.2, 32);
    L.clipToBounds = YES;
    if (useFilter) {
        L.filters = @[ [[IPRIdentityFilter alloc] init] ];
    }
    [root addSublayer:L];

    IPRLayer *child = [[IPRLayer alloc] init];
    child.frame = CGRectMake(0, 0, childWidth, 32);
    child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:IPRRed];
    [L addSublayer:child];

    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(output, 19, 16, IPRRed, 0.02f);
    IPRAssertPixel(output, 20, 16, IPRClear, 0.02f);
    IPRAssertPixel(output, 21, 16, IPRClear, 0.02f);
}

- (void)testFractionalClip {
    IPR_REQUIRE_METAL();
    [self _runFractionalClipWithFilter:NO childWidth:32];
    [self _runFractionalClipWithFilter:YES childWidth:32];
    [self _runFractionalClipWithFilter:NO childWidth:20.2];
    [self _runFractionalClipWithFilter:YES childWidth:20.2];
}

// (e) A clipped gradient equals the unclipped render at the same pixels.
- (void)testClippedGradientMatchesUnclipped {
    IPR_REQUIRE_METAL();

    IPRTestOutput *outputs[2];
    for (int pass = 0; pass < 2; ++pass) {
        IPRLayer *root = [[IPRLayer alloc] init];
        root.frame = CGRectMake(0, 0, 64, 64);

        IPRLayer *L = [[IPRLayer alloc] init];
        L.frame = CGRectMake(0, 0, 64, 64);
        L.clipToBounds = (pass == 1);
        [root addSublayer:L];

        IPRLayer *child = [[IPRLayer alloc] init];
        child.frame = CGRectMake(0, 0, 64, 64);
        child.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(64, 64)
                                                              topLeft:IPRRed topRight:IPRGreen
                                                           bottomLeft:IPRBlue bottomRight:IPRWhite];
        [L addSublayer:child];
        if (pass == 1) {
            L.frame = CGRectMake(0, 0, 40, 64);   // clip mid-way through the content
        }
        outputs[pass] = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    }
    for (NSUInteger x = 0; x < 40; ++x) {
        simd_float4 a = [outputs[0] pixelAtX:x y:20];
        simd_float4 b = [outputs[1] pixelAtX:x y:20];
        XCTAssertTrue(IPRPixelEquals(a, b, 0.5f / 255.0f), @"column %lu differs", (unsigned long)x);
    }
    IPRAssertPixel(outputs[1], 40, 20, IPRClear, 0.02f);
}

// (e) A clip that leaves less than one texel is safe.
- (void)testSubTexelClipIsSafe {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 32, 32);
    IPRLayer *L = [[IPRLayer alloc] init];
    L.frame = CGRectMake(0, 0, 0.25, 32);
    L.clipToBounds = YES;
    [root addSublayer:L];
    IPRLayer *child = [[IPRLayer alloc] init];
    child.frame = CGRectMake(0, 0, 32, 32);
    child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:IPRRed];
    [L addSublayer:child];

    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    // The first pixel centre is x=0.5, outside the [0,0.25) clip.
    IPRAssertPixel(output, 0, 16, IPRClear, 0.02f);
    IPRAssertPixel(output, 1, 16, IPRClear, 0.02f);
}

// Interleaved textures (atlas, offscreen, atlas) with overlaps: three draws, later layers on top.
- (void)testInterleavedTexturesKeepPaintersOrder {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *a = [[IPRLayer alloc] init]; a.frame = CGRectMake(0, 0, 20, 20);
    a.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(20, 20) color:IPRRed];
    [root addSublayer:a];
    IPRLayer *b = [[IPRLayer alloc] init]; b.frame = CGRectMake(10, 10, 20, 20);
    b.filters = @[ [[IPRIdentityFilter alloc] init] ];   // its own texture
    IPRLayer *bContent = [[IPRLayer alloc] init]; bContent.frame = CGRectMake(0, 0, 20, 20);
    bContent.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(20, 20) color:IPRBlue];
    [b addSublayer:bContent];
    [root addSublayer:b];
    IPRLayer *c = [[IPRLayer alloc] init]; c.frame = CGRectMake(20, 20, 20, 20);
    c.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(20, 20) color:IPRGreen];
    [root addSublayer:c];
    IPRLayer *d = [[IPRLayer alloc] init]; d.frame = CGRectMake(40, 40, 10, 10);   // overlaps nothing: merges with an earlier atlas draw
    d.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(10, 10) color:IPRRed];
    [root addSublayer:d];

    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(output, 5, 5, IPRRed, 0.02f);
    IPRAssertPixel(output, 15, 15, IPRBlue, 0.02f);    // B over A
    IPRAssertPixel(output, 25, 25, IPRGreen, 0.02f);   // C over B
    IPRAssertPixel(output, 35, 35, IPRGreen, 0.02f);
    IPRAssertPixel(output, 45, 45, IPRRed, 0.02f);
    IPRAssertPixel(output, 50, 50, IPRClear, 0.02f);
}

- (void)testTopmostOverlappingLayerWins {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 32, 32);
    simd_float4 colors[3] = { IPRRed, IPRGreen, IPRBlue };
    CGRect rects[3] = { CGRectMake(0, 0, 10, 10), CGRectMake(5, 5, 10, 10), CGRectMake(12, 12, 10, 10) };
    for (int i = 0; i < 3; ++i) {
        IPRLayer *L = [[IPRLayer alloc] init];
        L.frame = rects[i];
        L.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(10, 10) color:colors[i]];
        [root addSublayer:L];
    }
    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(output, 2, 2, IPRRed, 0.02f);
    IPRAssertPixel(output, 7, 7, IPRGreen, 0.02f);    // B over A
    IPRAssertPixel(output, 13, 13, IPRBlue, 0.02f);   // C over B
}

// (c) Bucket boundary: 32.2 pt wide offscreen layer.
- (void)testBucketBoundaryOffscreen {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *L = [[IPRLayer alloc] init];
    L.frame = CGRectMake(0, 0, 32.2, 32);
    L.clipToBounds = YES;
    L.filters = @[ [[IPRIdentityFilter alloc] init] ];
    [root addSublayer:L];
    IPRLayer *child = [[IPRLayer alloc] init];
    child.frame = CGRectMake(0, 0, 64, 32);
    child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(64, 32) color:IPRRed];
    [L addSublayer:child];

    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(output, 31, 16, IPRRed, 0.02f);
    IPRAssertPixel(output, 32, 16, IPRClear, 0.02f);
    IPRAssertPixel(output, 33, 16, IPRClear, 0.02f);
}

@end
