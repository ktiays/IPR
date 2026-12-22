//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <algorithm>

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRSDFLayer.h"

/// IPRBlurFilter: the halo past the bounds, clipping, backdrop captures with their margin, target
/// edges, drawn children, pass-through, invalidation and rejected inputs.
@interface IPRBlurTests : XCTestCase
@end

@implementation IPRBlurTests

static IPRLayer *IPRBlurSolidLayer(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

static IPRBlurFilter *IPRBlur(CGFloat radius) {
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = radius;
    return blur;
}

static IPRBackdropLayer *IPRBlurBackdrop(CGRect frame, CGFloat radius) {
    IPRBackdropLayer *layer = [IPRBackdropLayer new];
    layer.frame = frame;
    layer.filters = @[ IPRBlur(radius) ];
    return layer;
}

// MARK: - Ordinary layers

// The halo reaches past the layer's frame, falls off monotonically, keeps the input's hue, and
// is cropped by clipToBounds.
- (void)testBlurDrawsBeyondFrameAndClipsToBounds {
    IPR_REQUIRE_METAL();
    for (BOOL clipped : {NO, YES}) {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
        IPRLayer *layer = IPRBlurSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
        layer.clipToBounds = clipped;
        layer.filters = @[ IPRBlur(4) ];
        [root addSublayer:layer];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];

        simd_float4 centre = [out pixelAtX:32 y:32];
        XCTAssertGreaterThan(centre.w, 0.85f);                           // 2 sigma to every edge
        XCTAssertEqualWithAccuracy(centre.x, centre.w, .02f);            // premultiplied red
        XCTAssertLessThan(centre.y + centre.z, .02f);
        simd_float4 edge = [out pixelAtX:24 y:32];
        simd_float4 outside = [out pixelAtX:20 y:32];                    // 4 px past the left edge
        if (clipped) {
            XCTAssertTrue(IPRPixelEquals(outside, IPRClear, .01f), @"%f", outside.w);
            XCTAssertGreaterThan(edge.w, 0.3f);                          // half plane at the crop
            XCTAssertLessThan(edge.w, 0.7f);
        } else {
            XCTAssertGreaterThan(outside.w, 0.05f);
            XCTAssertLessThan(outside.w, 0.4f);
            XCTAssertEqualWithAccuracy(outside.x, outside.w, .02f);
            XCTAssertLessThan(outside.y + outside.z, .02f);
            simd_float4 farther = [out pixelAtX:16 y:32];
            XCTAssertLessThan(farther.w, outside.w);                     // monotonic falloff
            XCTAssertGreaterThan(farther.w, 0.0f);
            XCTAssertEqualWithAccuracy([out pixelAtX:43 y:32].w, outside.w, .03f);   // symmetric
        }
        IPRAssertPixel(out, 4, 4, IPRClear, .01f);
    }
}

// Below half a pixel the input passes through untouched.
- (void)testZeroRadiusPassesThrough {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRBlurSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
    layer.filters = @[ IPRBlur(0) ];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRRed, .01f);
    IPRAssertPixel(out, 24, 24, IPRRed, .01f);
    IPRAssertPixel(out, 39, 39, IPRRed, .01f);
    IPRAssertPixel(out, 23, 32, IPRClear, .01f);
    IPRAssertPixel(out, 40, 32, IPRClear, .01f);

    // On a backdrop the pass-through is the target itself: nothing is drawn.
    IPRLayer *root2 = [IPRLayer new]; root2.frame = CGRectMake(0, 0, 64, 64);
    [root2 addSublayer:IPRBlurSolidLayer(CGRectMake(0, 0, 64, 64), IPRGreen)];
    [root2 addSublayer:IPRBlurBackdrop(CGRectMake(24, 24, 16, 16), 0)];
    out = [[IPRTestHarness harnessWithLayer:root2 renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRGreen, .01f);
    IPRAssertPixel(out, 24, 24, IPRGreen, .01f);
}

// A radius change requests a frame and changes the output.
- (void)testRadiusChangeRequestsFrame {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRBlurSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
    IPRBlurFilter *blur = IPRBlur(2);
    layer.filters = @[ blur ];
    [root addSublayer:layer];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    const float narrow = [out pixelAtX:20 y:32].w;
    NSUInteger frames = out.frameCount;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames, @"no request, no frame");
    blur.radius = 6;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 1);
    XCTAssertGreaterThan([out pixelAtX:20 y:32].w, narrow + 0.05f);
}

// A pooled raster keeps stale texels beyond its valid region: a later, smaller blur in the same
// bucket must not pick up the earlier frame's color.
- (void)testBlurNeverReadsStalePoolTexels {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *large = IPRBlurSolidLayer(CGRectMake(12, 12, 40, 40), IPRRed);   // raster 64 px
    large.filters = @[ IPRBlur(4) ];
    [root addSublayer:large];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [h render];
    [large removeFromSuperlayer];
    IPRLayer *small = IPRBlurSolidLayer(CGRectMake(22, 22, 20, 20), IPRWhite);   // raster 44 px, same bucket
    small.filters = @[ IPRBlur(4) ];
    [root addSublayer:small];
    IPRTestOutput *out = [h render];
    for (NSUInteger x = 8; x < 56; x += 3) {
        for (NSUInteger y = 8; y < 56; y += 3) {
            simd_float4 pixel = [out pixelAtX:x y:y];
            XCTAssertEqualWithAccuracy(pixel.x, pixel.y, .02f, @"(%lu, %lu)", (unsigned long)x, (unsigned long)y);   // white, never red
            XCTAssertEqualWithAccuracy(pixel.z, pixel.w, .02f, @"(%lu, %lu)", (unsigned long)x, (unsigned long)y);
        }
    }
    XCTAssertGreaterThan([out pixelAtX:32 y:32].w, 0.9f);
}

// A field is not color: the layer is not drawn.
- (void)testFieldInputIsRejected {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    IPRSDFLayer *sdf = [IPRSDFLayer new]; sdf.frame = CGRectMake(8, 8, 48, 48); [root addSublayer:sdf];
    sdf.effect = [IPRSDFOutputEffect new];
    [sdf addSublayer:IPRMakeSDFElement(CGRectMake(8, 8, 32, 32), 4, IPRCornerCurveCircular)];
    sdf.filters = @[ IPRBlur(4) ];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRClear, .01f);
}

// MARK: - Backdrop layers

// The requirement: a blurred window over a uniform backdrop stays opaque to its corners, because
// the capture extends past the window by the blur's reach.
- (void)testBackdropBlurKeepsEdgesOpaque {
    IPR_REQUIRE_METAL();
    for (BOOL sampleable : {YES, NO}) {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
        [root addSublayer:IPRBlurSolidLayer(CGRectMake(0, 0, 64, 64), IPRGreen)];
        [root addSublayer:IPRBlurBackdrop(CGRectMake(24, 24, 16, 16), 4)];
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
        if (!sampleable) h.output.textureUsage = MTLTextureUsageRenderTarget;   // the engine's full-frame path
        IPRTestOutput *out = [h render];
        for (NSUInteger x : {24u, 32u, 39u}) {
            for (NSUInteger y : {24u, 32u, 39u}) {
                IPRAssertPixel(out, x, y, IPRGreen, .02f);
            }
        }
        IPRAssertPixel(out, 8, 8, IPRGreen, .01f);
    }
}

// The margin carries real content: what lies outside the window bleeds into it, and a seam
// inside the window is blurred.
- (void)testBackdropBlurReadsContentBeyondTheWindow {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRBlurSolidLayer(CGRectMake(0, 0, 32, 64), IPRRed)];
    [root addSublayer:IPRBlurSolidLayer(CGRectMake(32, 0, 32, 64), IPRBlue)];
    [root addSublayer:IPRBlurBackdrop(CGRectMake(24, 0, 16, 64), 4)];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];

    simd_float4 seam = [out pixelAtX:31 y:32];
    XCTAssertGreaterThan(seam.x, 0.3f); XCTAssertLessThan(seam.x, 0.7f);
    XCTAssertGreaterThan(seam.z, 0.3f); XCTAssertLessThan(seam.z, 0.7f);
    XCTAssertEqualWithAccuracy(seam.w, 1.0f, .02f);
    simd_float4 left = [out pixelAtX:24 y:32];    // the window's edge: red from the margin, not transparent
    XCTAssertGreaterThan(left.x, 0.9f);
    XCTAssertEqualWithAccuracy(left.w, 1.0f, .02f);
    simd_float4 right = [out pixelAtX:39 y:32];
    XCTAssertGreaterThan(right.z, 0.9f);
    XCTAssertEqualWithAccuracy(right.w, 1.0f, .02f);
    IPRAssertPixel(out, 16, 32, IPRRed, .01f);    // outside the window: untouched
    IPRAssertPixel(out, 47, 32, IPRBlue, .01f);
}

// At the target's edge the capture cannot extend: its edge texels are extended instead.
- (void)testBackdropBlurExtendsTheTargetEdge {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRBlurSolidLayer(CGRectMake(0, 0, 64, 64), IPRGreen)];
    [root addSublayer:IPRBlurBackdrop(CGRectMake(0, 0, 16, 16), 4)];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    for (NSUInteger x : {0u, 8u, 15u}) {
        for (NSUInteger y : {0u, 8u, 15u}) {
            IPRAssertPixel(out, x, y, IPRGreen, .02f);
        }
    }
}

// Sublayers draw over the capture before the blur, in a raster that keeps the margin.
- (void)testBackdropBlurDrawsChildrenOverTheBlurredCapture {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRBlurSolidLayer(CGRectMake(0, 0, 64, 64), IPRGreen)];
    IPRBackdropLayer *backdrop = IPRBlurBackdrop(CGRectMake(24, 24, 16, 16), 2);
    [backdrop addSublayer:IPRBlurSolidLayer(CGRectMake(4, 4, 8, 8), IPRRed)];
    [root addSublayer:backdrop];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    // The blur is the group's merged filter: it runs on the buffer, and the child is drawn over the
    // draw-up unblurred so the child's edge stays a sharp step.
    IPRAssertPixel(out, 32, 32, IPRRed, .02f);
    IPRAssertPixel(out, 28, 32, IPRRed, .02f);
    IPRAssertPixel(out, 27, 32, IPRGreen, .02f);
    for (NSUInteger x : {24u, 39u}) {
        for (NSUInteger y : {24u, 39u}) {
            IPRAssertPixel(out, x, y, IPRGreen, .05f);    // the window's corners stay opaque
        }
    }
}

// A second render scale keeps the same geometry in points.
- (void)testBackdropBlurAtRenderScaleTwo {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRBlurSolidLayer(CGRectMake(0, 0, 32, 64), IPRRed)];
    [root addSublayer:IPRBlurSolidLayer(CGRectMake(32, 0, 32, 64), IPRBlue)];
    [root addSublayer:IPRBlurBackdrop(CGRectMake(24, 0, 16, 64), 4)];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:2] render];
    simd_float4 seam = [out pixelAtX:63 y:64];
    XCTAssertGreaterThan(seam.x, 0.3f); XCTAssertLessThan(seam.x, 0.7f);
    XCTAssertEqualWithAccuracy(seam.w, 1.0f, .02f);
    simd_float4 left = [out pixelAtX:48 y:64];
    XCTAssertGreaterThan(left.x, 0.9f);
    XCTAssertEqualWithAccuracy(left.w, 1.0f, .02f);
    IPRAssertPixel(out, 32, 64, IPRRed, .01f);
}

@end
