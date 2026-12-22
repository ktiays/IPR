//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"

/// A layer's image shadow (a shadow without a path): growth past
/// the bounds, clipping, offset and colour, transforms and invalidation.
@interface IPRShadowTests : XCTestCase
@end

@implementation IPRShadowTests

static IPRLayer *IPRShadowSolidLayer(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

/// Gives `layer` an image shadow: no path, `shadowPathIsBounds` off.
static void IPRCastShadow(IPRLayer *layer, CGFloat radius, CGSize offset, simd_float4 color, float opacity) {
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceExtendedSRGB);
    const CGFloat components[] = {color.x, color.y, color.z, color.w};
    CGColorRef cgColor = CGColorCreate(space, components);
    layer.shadowColor = cgColor;
    layer.shadowRadius = radius;
    layer.shadowOffset = offset;
    layer.shadowOpacity = opacity;
    CGColorRelease(cgColor);
    CGColorSpaceRelease(space);
}

// The shadow reaches past the layer's frame and is cropped by clipToBounds.
- (void)testShadowDrawsBeyondFrameAndClipsToBounds {
    IPR_REQUIRE_METAL();
    for (BOOL clipped : {NO, YES}) {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
        IPRLayer *layer = IPRShadowSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
        layer.clipToBounds = clipped;
        IPRCastShadow(layer, 4, CGSizeZero, simd_make_float4(0, 0, 0, 1), 1);
        [root addSublayer:layer];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        IPRAssertPixel(out, 32, 32, IPRRed, .01f);            // the content is untouched
        IPRAssertPixel(out, 24, 32, IPRRed, .01f);            // and still at its place
        simd_float4 outside = [out pixelAtX:20 y:32];        // 4 px past the left edge
        if (clipped) {
            XCTAssertTrue(IPRPixelEquals(outside, IPRClear, .01f), @"%f", outside.w);
        } else {
            XCTAssertGreaterThan(outside.w, 0.1f);            // a Gaussian at one sigma: ~0.16 for a half plane
            XCTAssertLessThan(outside.w, 0.3f);
            XCTAssertLessThan(outside.x + outside.y + outside.z, .01f);   // black
            simd_float4 farther = [out pixelAtX:16 y:32];
            XCTAssertLessThan(farther.w, outside.w);          // monotonic falloff
        }
        IPRAssertPixel(out, 4, 4, IPRClear, .01f);
    }
}

- (void)testShadowOffsetColorAndOpacity {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRShadowSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
    IPRCastShadow(layer, 1, CGSizeMake(8, 0), IPRBlue, .5);
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 44, 32, simd_make_float4(0, 0, .5, .5), .02f);   // inside the shifted copy, past the content
    IPRAssertPixel(out, 20, 32, IPRClear, .01f);                        // nothing on the far side
    IPRAssertPixel(out, 32, 32, IPRRed, .01f);                          // opaque content hides the shadow
}

- (void)testShadowFollowsTransformAndParentClip {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *parent = [IPRLayer new]; parent.frame = CGRectMake(0, 0, 44, 64); parent.clipToBounds = YES; [root addSublayer:parent];
    IPRLayer *layer = IPRShadowSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
    IPRCastShadow(layer, 4, CGSizeZero, simd_make_float4(0, 0, 0, 1), 1);
    [parent addSublayer:layer];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    XCTAssertGreaterThan([out pixelAtX:20 y:32].w, 0.1f);
    XCTAssertGreaterThan([out pixelAtX:42 y:32].w, 0.1f);   // inside the parent
    IPRAssertPixel(out, 45, 32, IPRClear, .01f);           // the parent's clip crops the shadow
    layer.transform = CATransform3DMakeTranslation(-10, 0, 0);
    [h.renderer renderIfNeeded];
    IPRAssertPixel(out, 22, 32, IPRRed, .01f);             // the content moved
    XCTAssertGreaterThan([out pixelAtX:10 y:32].w, 0.1f);  // and so did its shadow
    XCTAssertLessThan([out pixelAtX:36 y:32].w, 0.05f);
}

- (void)testShadowParameterChangeRedraws {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRShadowSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
    IPRCastShadow(layer, 1, CGSizeZero, simd_make_float4(0, 0, 0, 1), 1);
    [root addSublayer:layer];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    const float before = [out pixelAtX:20 y:32].w;
    NSUInteger frames = out.frameCount;
    layer.shadowRadius = 6;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 1);
    XCTAssertGreaterThan([out pixelAtX:20 y:32].w, before);
    layer.shadowOpacity = 0;
    [h.renderer renderIfNeeded];
    IPRAssertPixel(out, 20, 32, IPRClear, .01f);
    IPRAssertPixel(out, 32, 32, IPRRed, .01f);
}

// Large radii take the blur's downsampled levels; the result stays a soft, monotonic falloff.
- (void)testLargeRadiusShadowIsSmooth {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 128, 128);
    IPRLayer *layer = IPRShadowSolidLayer(CGRectMake(48, 48, 32, 32), IPRRed);
    IPRCastShadow(layer, 12, CGSizeZero, simd_make_float4(0, 0, 0, 1), 1);
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:2] render];   // sigma 24 px
    float previous = 1.0f;
    for (NSUInteger x = 96; x >= 20; x -= 4) {   // from the left edge (96 px) outwards
        const float alpha = [out pixelAtX:x y:128].w;
        XCTAssertLessThanOrEqual(alpha, previous + 0.002f, @"x = %lu", (unsigned long)x);
        previous = alpha;
    }
    XCTAssertGreaterThan([out pixelAtX:80 y:128].w, 0.2f);
    XCTAssertLessThan([out pixelAtX:20 y:128].w, 0.02f);
}

// A projected layer with an ungrouped image shadow composites both the shadow and the layer content before projection.
- (void)testProjectedLayerImageShadowDrawsContentAndShadow {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 96, 96);
    IPRLayer *layer = IPRShadowSolidLayer(CGRectMake(32, 32, 32, 32), IPRRed);
    IPRCastShadow(layer, 6, CGSizeZero, simd_make_float4(0, 0, 0, 1), 0.5f);
    layer.transform = CATransform3DMakeRotation(0.25, 0, 0, 1);
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 48, 48, IPRRed, .01f);
    simd_float4 outside = [out pixelAtX:24 y:48];
    XCTAssertGreaterThan(outside.w, 0.05f);
    XCTAssertLessThan(outside.x + outside.y + outside.z, .02f);
    IPRAssertPixel(out, 4, 4, IPRClear, .01f);
}

@end
