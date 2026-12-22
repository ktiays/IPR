//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRBackdropLayer.h"
#include <algorithm>
#include <cmath>

/// Filter inputs: source layers routed to a filter, and backdrop layers.
@interface IPRFilterInputTests : XCTestCase
@end

@implementation IPRFilterInputTests

static IPRLayer *IPRSolidLayer(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

// A source remains visible while its local output is also supplied to the filter.
- (void)testSourceReferencePreservesOrdinaryComposition {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *host = IPRSolidLayer(CGRectMake(0, 0, 64, 64), IPRGreen); [root addSublayer:host];
    IPRLayer *source = IPRSolidLayer(CGRectMake(8, 8, 16, 16), IPRRed); [host addSublayer:source];
    IPRIdentityFilter *capture = [IPRIdentityFilter new]; capture.sourceLayers = @[source];
    host.filters = @[capture];

    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    IPRAssertPixel(out, 16, 16, IPRRed, .01f);
    IPRLayerRenderContent *result = [capture.capturedSources objectForKey:source];
    XCTAssertNotNil(result);
    XCTAssertTrue(CGRectEqualToRect(result.frame, CGRectMake(8, 8, 16, 16)), @"%@", NSStringFromRect(result.frame));
    XCTAssertEqual(result.encoding.kind, IPRRenderContentKindColor);
    IPRTextureReadback *texels = [[IPRTextureReadback alloc] initWithTexture:result.texture device:h.device];
    XCTAssertTrue(IPRPixelEquals([texels pixelAtX:4 y:4], IPRRed, .01f));

    NSUInteger frames = out.frameCount, applied = capture.applyCount;
    source.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 16) color:IPRBlue];
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 1);
    XCTAssertEqual(capture.applyCount, applied + 1);
    IPRAssertPixel(out, 16, 16, IPRBlue, .01f);
    source.compositesInParent = NO;
    [h render];
    IPRAssertPixel(out, 16, 16, IPRGreen, .01f);
    XCTAssertNotNil([capture.capturedSources objectForKey:source]);
}

// Sibling sources and multiple consumers share a result without changing painter order.
- (void)testSourcesMayBeSiblingsAndHaveMultipleConsumers {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *a = IPRSolidLayer(CGRectMake(0, 0, 32, 32), IPRRed); [root addSublayer:a];
    IPRLayer *b = IPRSolidLayer(CGRectMake(32, 0, 32, 32), IPRBlue); [root addSublayer:b];
    IPRIdentityFilter *sibling = [IPRIdentityFilter new]; sibling.sourceLayers = @[b]; a.filters = @[sibling];

    IPRLayer *c = IPRSolidLayer(CGRectMake(0, 32, 64, 32), IPRGreen); [root addSublayer:c];
    IPRLayer *d = IPRSolidLayer(CGRectMake(0, 0, 8, 8), IPRWhite); [c addSublayer:d];
    IPRIdentityFilter *first = [IPRIdentityFilter new]; first.sourceLayers = @[d];
    IPRIdentityFilter *second = [IPRIdentityFilter new]; second.sourceLayers = @[d];
    c.filters = @[first, second];

    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, IPRRed, .01f);
    IPRAssertPixel(out, 48, 16, IPRBlue, .01f);
    XCTAssertEqual(sibling.applyCount, 1u);
    IPRAssertPixel(out, 32, 48, IPRGreen, .01f);
    XCTAssertEqual(first.applyCount, 1u);
    XCTAssertEqual(second.applyCount, 1u);
    XCTAssertEqual([first.capturedSources objectForKey:d].texture, [second.capturedSources objectForKey:d].texture);
}

static IPRBackdropLayer *IPRBackdrop(CGRect frame, IPRIdentityFilter *filter) {
    IPRBackdropLayer *layer = [IPRBackdropLayer new];
    layer.frame = frame;
    layer.filters = filter ? @[filter] : @[];
    return layer;
}

static IPRLayer *IPRQuadrants(CGRect frame) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRQuadrantContent alloc] initWithPixelSize:frame.size topLeft:IPRRed topRight:IPRBlue bottomLeft:IPRGreen bottomRight:IPRWhite];
    return layer;
}

// MARK: - Backdrop layers

- (void)testBackdropLayerFiltersItsGroupsBuffer {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRQuadrants(CGRectMake(0, 0, 64, 64))];
    IPRIdentityFilter *capture = [IPRIdentityFilter new];
    IPRBackdropLayer *backdrop = IPRBackdrop(CGRectMake(8, 8, 16, 16), capture); [root addSublayer:backdrop];

    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    XCTAssertEqual(capture.applyCount, 1u);
    XCTAssertTrue(capture.capturedTexture != out.texture);
    XCTAssertEqual(capture.capturedTexture.width, 64u);
    XCTAssertEqual(capture.capturedTexture.height, 64u);
    XCTAssertTrue(CGRectEqualToRect(capture.capturedInput.frame, CGRectMake(0, 0, 16, 16)), @"%@", NSStringFromRect(capture.capturedInput.frame));
    CGRect atlas = capture.capturedInput.atlasRect;
    XCTAssertEqualWithAccuracy(atlas.origin.x, 0, 1e-9);
    XCTAssertEqualWithAccuracy(atlas.origin.y, 0, 1e-9);
    XCTAssertEqualWithAccuracy(atlas.size.width, 16.0 / 64, 1e-9);
    XCTAssertEqualWithAccuracy(atlas.size.height, 16.0 / 64, 1e-9);
    IPRAssertPixel(out, 12, 12, IPRRed, .01f);
    IPRAssertPixel(out, 40, 12, IPRBlue, .01f);
    IPRAssertPixel(out, 12, 40, IPRGreen, .01f);
    IPRAssertPixel(out, 40, 40, IPRWhite, .01f);
    XCTAssertNil(backdrop.content);
    XCTAssertThrowsSpecificNamed(backdrop.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(4, 4) color:IPRRed], NSException, NSInvalidArgumentException);
}

// The capture holds what was appended before the backdrop, over its bounds: a filter's reach does
// not widen it; later siblings are not in it and draw over the output.
- (void)testBackdropCaptureFollowsDrawOrder {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRSolidLayer(CGRectMake(0, 0, 28, 64), IPRRed)];
    IPRIdentityFilter *capture = [IPRIdentityFilter new]; capture.inputMargin = 10; capture.snapshotsInput = YES;
    [root addSublayer:IPRBackdrop(CGRectMake(24, 0, 16, 64), capture)];
    [root addSublayer:IPRSolidLayer(CGRectMake(32, 0, 32, 64), IPRGreen)];

    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    XCTAssertEqual(capture.applyCount, 1u);
    XCTAssertTrue(CGRectEqualToRect(capture.capturedInput.frame, CGRectMake(0, 0, 16, 64)), @"%@", NSStringFromRect(capture.capturedInput.frame));
    IPRTextureReadback *texels = [[IPRTextureReadback alloc] initWithTexture:capture.inputSnapshot device:h.device];
    XCTAssertTrue(IPRPixelEquals([texels pixelAtX:1 y:32], IPRRed, .01f));      // root x = 25: the red sibling
    XCTAssertTrue(IPRPixelEquals([texels pixelAtX:12 y:32], IPRClear, .01f));   // root x = 36: green not yet drawn
    IPRAssertPixel(out, 44, 32, IPRGreen, .01f);
    IPRAssertPixel(out, 28, 32, IPRClear, .01f);
    IPRAssertPixel(out, 8, 32, IPRRed, .01f);
}

// A filter's reach leaves the capture: the buffer matches the backdrop's bounds, including at the
// target's edge.
- (void)testFilterReachLeavesTheCapture {
    IPR_REQUIRE_METAL();
    for (int atEdge = 0; atEdge < 2; ++atEdge) {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
        IPRIdentityFilter *capture = [IPRIdentityFilter new]; capture.inputMargin = 4;
        [root addSublayer:IPRBackdrop(atEdge ? CGRectMake(0, 0, 16, 16) : CGRectMake(8, 8, 16, 16), capture)];
        [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        CGRect expected = CGRectMake(0, 0, 16, 16);
        XCTAssertTrue(CGRectEqualToRect(capture.capturedInput.frame, expected), @"%@", NSStringFromRect(capture.capturedInput.frame));
        XCTAssertTrue(CGSizeEqualToSize(capture.capturedDrawableSize, CGSizeMake(16, 16)));
    }
}

- (void)testMarginWidthExtendsCapture {
    IPR_REQUIRE_METAL();
    const CGFloat supports[] = {2, 8};
    for (CGFloat support : supports) {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
        IPRIdentityFilter *capture = [IPRIdentityFilter new]; capture.inputMargin = support;
        IPRBackdropLayer *backdrop = IPRBackdrop(CGRectMake(16, 16, 16, 16), capture);
        XCTAssertEqual(backdrop.marginWidth, 0);
        backdrop.marginWidth = -1;
        XCTAssertEqual(backdrop.marginWidth, -1);
        backdrop.marginWidth = 6;
        backdrop.marginWidth = NAN;
        backdrop.marginWidth = INFINITY;
        XCTAssertEqual(backdrop.marginWidth, 6);
        [root addSublayer:backdrop];
        [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        const CGRect expected = CGRectMake(0, 0, 28, 28);
        XCTAssertTrue(CGRectEqualToRect(capture.capturedInput.frame, expected), @"%@", NSStringFromRect(capture.capturedInput.frame));
        XCTAssertTrue(CGSizeEqualToSize(capture.capturedDrawableSize, CGSizeMake(28, 28)));
    }
}

// Inside a filtered group the backdrop sees through to the frame beneath the group; the group's
// own earlier sublayers are not part of the capture.
- (void)testBackdropInsideFilteredGroupSeesThroughToTheFrame {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRSolidLayer(CGRectMake(0, 0, 64, 64), IPRRed)];
    IPRLayer *group = [IPRLayer new]; group.frame = root.frame; group.filters = @[[IPRIdentityFilter new]]; [root addSublayer:group];
    [group addSublayer:IPRSolidLayer(CGRectMake(0, 0, 64, 64), IPRBlue)];
    IPRIdentityFilter *capture = [IPRIdentityFilter new]; capture.snapshotsInput = YES;
    [group addSublayer:IPRBackdrop(CGRectMake(32, 0, 32, 64), capture)];

    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    XCTAssertEqual(capture.applyCount, 1u);
    IPRTextureReadback *texels = [[IPRTextureReadback alloc] initWithTexture:capture.inputSnapshot device:h.device];
    XCTAssertTrue(IPRPixelEquals([texels pixelAtX:8 y:32], IPRRed, .01f), @"the frame, not the group's blue");
    IPRAssertPixel(out, 16, 32, IPRBlue, .01f);
    IPRAssertPixel(out, 48, 32, IPRRed, .01f);   // the copied frame drawn into the group, over its blue
}

// Nested filtered groups add their raster origins; each capture covers its backdrop's bounds.
- (void)testNestedFilteredGroupsSumTheirOffsetsAndClampAtTheFrameEdge {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRQuadrants(CGRectMake(0, 0, 64, 64))];
    IPRLayer *a = [IPRLayer new]; a.frame = CGRectMake(8, 8, 48, 48); a.filters = @[[IPRIdentityFilter new]]; [root addSublayer:a];
    IPRLayer *b = [IPRLayer new]; b.frame = CGRectMake(8, 8, 40, 40); b.filters = @[[IPRIdentityFilter new]]; [a addSublayer:b];
    IPRIdentityFilter *inner = [IPRIdentityFilter new]; inner.snapshotsInput = YES;
    [b addSublayer:IPRBackdrop(CGRectMake(8, 8, 16, 16), inner)];        // root (24, 24, 16, 16)
    IPRIdentityFilter *edge = [IPRIdentityFilter new]; edge.inputMargin = 8;
    [b addSublayer:IPRBackdrop(CGRectMake(0, 0, 16, 16), edge)];         // root (16, 16, 16, 16)

    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [h render];
    IPRTextureReadback *texels = [[IPRTextureReadback alloc] initWithTexture:inner.inputSnapshot device:h.device];
    XCTAssertTrue(IPRPixelEquals([texels pixelAtX:4 y:4], IPRRed, .01f));      // root (28, 28)
    XCTAssertTrue(IPRPixelEquals([texels pixelAtX:12 y:12], IPRWhite, .01f));  // root (36, 36)
    XCTAssertTrue(CGRectEqualToRect(edge.capturedInput.frame, CGRectMake(0, 0, 16, 16)), @"%@", NSStringFromRect(edge.capturedInput.frame));
}

- (void)testTransformedBackdropAndAncestorCapture {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRSolidLayer(CGRectMake(0, 0, 64, 64), IPRRed)];
    IPRIdentityFilter *rotated = [IPRIdentityFilter new];
    IPRBackdropLayer *backdrop = IPRBackdrop(CGRectMake(16, 16, 32, 32), rotated);
    backdrop.transform = CATransform3DMakeRotation(.3, 0, 0, 1);
    [backdrop addSublayer:IPRSolidLayer(CGRectMake(0, 0, 32, 32), IPRGreen)];
    [root addSublayer:backdrop];
    IPRLayer *container = [IPRLayer new]; container.frame = CGRectMake(16, 16, 32, 32);
    container.transform = CATransform3DMakeRotation(.3, 0, 0, 1); [root addSublayer:container];
    IPRIdentityFilter *underRotated = [IPRIdentityFilter new];
    [container addSublayer:IPRBackdrop(CGRectMake(0, 0, 32, 32), underRotated)];

    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    // A rotated backdrop captures what is beneath it as one under a rotated container does, and
    // its green sublayer draws over it; the later backdrop captures that green.
    XCTAssertEqual(rotated.applyCount, 1u);
    XCTAssertEqual(underRotated.applyCount, 1u);
    IPRAssertPixel(out, 32, 32, IPRGreen, .01f);
}

- (void)testBackdropSourcesResolveAtTheirOriginalPosition {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRSolidLayer(CGRectMake(0, 0, 64, 64), IPRRed)];
    IPRLayer *host = [IPRLayer new]; host.frame = root.frame; [root addSublayer:host];
    IPRLayer *source = IPRSolidLayer(CGRectMake(0, 0, 32, 32), IPRGreen); [host addSublayer:source];
    IPRIdentityFilter *insideSource = [IPRIdentityFilter new];
    [source addSublayer:IPRBackdrop(CGRectMake(0, 0, 32, 32), insideSource)];
    IPRIdentityFilter *asSource = [IPRIdentityFilter new];
    IPRBackdropLayer *bound = IPRBackdrop(CGRectMake(32, 32, 32, 32), asSource); [host addSublayer:bound];
    IPRIdentityFilter *consumer = [IPRIdentityFilter new]; consumer.sourceLayers = @[source, bound]; host.filters = @[consumer];

    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    XCTAssertEqual(insideSource.applyCount, 1u);
    XCTAssertEqual(asSource.applyCount, 1u);
    XCTAssertNotNil([consumer.capturedSources objectForKey:source]);
    XCTAssertNotNil([consumer.capturedSources objectForKey:bound]);
    IPRAssertPixel(out, 16, 16, IPRRed, .01f);   // backdrop preserves the enclosing capture context
}

// A backdrop without filters copies the frame into the filtered group that contains it.
- (void)testUnfilteredBackdropCopiesTheFrameIntoAFilteredGroup {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRSolidLayer(CGRectMake(0, 0, 32, 64), IPRRed)];
    IPRIdentityFilter *groupCapture = [IPRIdentityFilter new]; groupCapture.snapshotsInput = YES;
    IPRLayer *group = [IPRLayer new]; group.frame = root.frame; group.filters = @[groupCapture]; [root addSublayer:group];
    [group addSublayer:IPRBackdrop(CGRectMake(0, 0, 64, 64), nil)];

    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    IPRTextureReadback *texels = [[IPRTextureReadback alloc] initWithTexture:groupCapture.inputSnapshot device:h.device];
    XCTAssertTrue(IPRPixelEquals([texels pixelAtX:8 y:32], IPRRed, .01f));
    XCTAssertTrue(IPRPixelEquals([texels pixelAtX:48 y:32], IPRClear, .01f));
    IPRAssertPixel(out, 8, 32, IPRRed, .01f);
    IPRAssertPixel(out, 48, 32, IPRClear, .01f);
}

// A failing filter on a deferred group hides the group; a failed child inside it hides only itself.
- (void)testDeferredGroupFailuresAreContained {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *outside = IPRSolidLayer(CGRectMake(0, 0, 32, 64), IPRRed); [root addSublayer:outside];

    IPRLayer *broken = [IPRLayer new]; broken.frame = CGRectMake(32, 0, 32, 32); [root addSublayer:broken];
    IPRIdentityFilter *bad = [IPRIdentityFilter new]; bad.sourceLayers = @[[IPRLayer new]]; broken.filters = @[bad];
    [broken addSublayer:IPRBackdrop(CGRectMake(0, 0, 32, 32), [IPRIdentityFilter new])];
    [broken addSublayer:IPRSolidLayer(CGRectMake(0, 0, 32, 32), IPRGreen)];

    IPRLayer *partial = [IPRLayer new]; partial.frame = CGRectMake(32, 32, 32, 32); partial.filters = @[[IPRIdentityFilter new]]; [root addSublayer:partial];
    IPRSolidColorContent *failing = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 32) color:IPRBlue]; failing.failRendering = YES;
    IPRLayer *failed = [IPRLayer new]; failed.frame = CGRectMake(0, 0, 16, 32); failed.content = failing; [partial addSublayer:failed];
    [partial addSublayer:IPRBackdrop(CGRectMake(0, 0, 32, 32), [IPRIdentityFilter new])];
    [partial addSublayer:IPRSolidLayer(CGRectMake(16, 0, 16, 32), IPRGreen)];

    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    XCTAssertEqual(bad.applyCount, 0u);
    IPRAssertPixel(out, 48, 16, IPRClear, .01f);   // the broken group is not drawn
    IPRAssertPixel(out, 40, 48, IPRClear, .01f);   // the failed child is not drawn
    IPRAssertPixel(out, 56, 48, IPRGreen, .01f);   // its sibling is
    IPRAssertPixel(out, 16, 32, IPRRed, .01f);
}

// Sublayers of a backdrop layer draw over the capture before its filters; the output takes the layer's opacity.
- (void)testSublayersDrawOverTheCaptureBeforeFilters {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRSolidLayer(CGRectMake(0, 0, 32, 64), IPRRed)];
    IPRIdentityFilter *copy = [IPRIdentityFilter new];
    IPRBackdropLayer *backdrop = IPRBackdrop(root.frame, copy); backdrop.opacity = .5; [root addSublayer:backdrop];
    [backdrop addSublayer:IPRSolidLayer(CGRectMake(16, 16, 32, 32), IPRGreen)];

    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    XCTAssertEqual(copy.applyCount, 1u);
    XCTAssertTrue(copy.capturedTexture != out.texture, @"drawn sublayers need a raster of their own");
    IPRAssertPixel(out, 8, 8, IPRRed, .01f);
    simd_float4 leftExpected = { .5f, .5f, 0, 1 };
    simd_float4 rightExpected = { 0, .5f, 0, .5f };
    IPRAssertPixel(out, 24, 32, leftExpected, .01f);
    IPRAssertPixel(out, 40, 32, rightExpected, .01f);
    IPRAssertPixel(out, 56, 8, IPRClear, .01f);
}

// A filtered group containing a backdrop and content is filtered as one unit, bounded to the group.
- (void)testFilteredGroupFiltersTheBackdropAndContentTogether {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRSolidLayer(CGRectMake(0, 0, 32, 64), IPRRed)];
    IPRLayer *panel = [IPRLayer new]; panel.frame = CGRectMake(0, 0, 64, 48); [root addSublayer:panel];
    IPRIdentityFilter *whole = [IPRIdentityFilter new]; whole.snapshotsInput = YES; panel.filters = @[whole];
    IPRIdentityFilter *copy = [IPRIdentityFilter new];
    [panel addSublayer:IPRBackdrop(CGRectMake(0, 0, 64, 48), copy)];
    [panel addSublayer:IPRSolidLayer(CGRectMake(16, 16, 32, 16), IPRGreen)];

    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    XCTAssertEqual(copy.applyCount, 1u);
    XCTAssertEqual(whole.applyCount, 1u);
    XCTAssertTrue(CGSizeEqualToSize(whole.capturedDrawableSize, CGSizeMake(64, 48)));
    XCTAssertEqual(whole.capturedInput.encoding.kind, IPRRenderContentKindColor);
    IPRTextureReadback *texels = [[IPRTextureReadback alloc] initWithTexture:whole.inputSnapshot device:h.device];
    XCTAssertTrue(IPRPixelEquals([texels pixelAtX:8 y:8], IPRRed, .01f));       // the copied backdrop
    XCTAssertTrue(IPRPixelEquals([texels pixelAtX:24 y:24], IPRGreen, .01f));   // the panel's content over it
    XCTAssertTrue(IPRPixelEquals([texels pixelAtX:56 y:8], IPRClear, .01f));    // nothing beneath on the right
    IPRAssertPixel(out, 8, 8, IPRRed, .01f);
    IPRAssertPixel(out, 24, 24, IPRGreen, .01f);
    IPRAssertPixel(out, 40, 24, IPRGreen, .01f);
    IPRAssertPixel(out, 8, 56, IPRRed, .01f);      // below the panel: untouched backdrop
    IPRAssertPixel(out, 56, 8, IPRClear, .01f);
}

// A drawable without ShaderRead makes the frame render into one full-frame texture, copied at the end.
- (void)testFullFrameFallbackWhenTheDrawableCannotBeSampled {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRQuadrants(CGRectMake(0, 0, 64, 64))];
    IPRIdentityFilter *capture = [IPRIdentityFilter new];
    [root addSublayer:IPRBackdrop(CGRectMake(8, 8, 16, 16), capture)];

    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    h.output.textureUsage = MTLTextureUsageRenderTarget;
    IPRTestOutput *out = [h render];
    XCTAssertEqual(capture.applyCount, 1u);
    XCTAssertTrue(capture.capturedTexture != out.texture);
    IPRAssertPixel(out, 12, 12, IPRRed, .01f);
    IPRAssertPixel(out, 40, 12, IPRBlue, .01f);
    IPRAssertPixel(out, 12, 40, IPRGreen, .01f);
    IPRAssertPixel(out, 40, 40, IPRWhite, .01f);
}

// A filter that draws beyond its input grows the layer's raster and the enclosing boxes; the
// grown output still composites at the layer's place, and clipToBounds crops it to the bounds.
- (void)testFilterOutputGrowthEnlargesRasterAndAncestors {
    IPR_REQUIRE_METAL();
    for (BOOL clipped : {NO, YES}) {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
        IPRLayer *parent = [IPRLayer new]; parent.frame = CGRectMake(16, 16, 32, 32);
        IPRIdentityFilter *parentCapture = [IPRIdentityFilter new]; parent.filters = @[parentCapture];
        [root addSublayer:parent];
        IPRLayer *layer = IPRSolidLayer(CGRectMake(0, 0, 32, 32), IPRRed); layer.clipToBounds = clipped;
        IPRIdentityFilter *growing = [IPRIdentityFilter new]; growing.outputGrowth = 4;
        IPRIdentityFilter *capture = [IPRIdentityFilter new];
        layer.filters = @[growing, capture]; [parent addSublayer:layer];

        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        const CGFloat expected = clipped ? 32 : 40;
        XCTAssertTrue(CGSizeEqualToSize(capture.capturedDrawableSize, CGSizeMake(expected, expected)), @"%@", NSStringFromSize(capture.capturedDrawableSize));
        XCTAssertTrue(CGSizeEqualToSize(parentCapture.capturedDrawableSize, CGSizeMake(expected, expected)), @"%@", NSStringFromSize(parentCapture.capturedDrawableSize));
        IPRAssertPixel(out, 16, 16, IPRRed, .01f);
        IPRAssertPixel(out, 47, 47, IPRRed, .01f);
        IPRAssertPixel(out, 14, 14, IPRClear, .01f);   // the margin holds nothing for an identity chain
        IPRAssertPixel(out, 49, 49, IPRClear, .01f);
    }
}

- (void)testBackdropIgnoresOutputGrowth {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRSolidLayer(root.frame, IPRGreen)];
    IPRIdentityFilter *growing = [IPRIdentityFilter new]; growing.outputGrowth = 4;
    IPRBackdropLayer *backdrop = IPRBackdrop(CGRectMake(16, 16, 32, 32), growing); [root addSublayer:backdrop];
    [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    XCTAssertTrue(CGSizeEqualToSize(growing.capturedDrawableSize, CGSizeMake(32, 32)), @"%@", NSStringFromSize(growing.capturedDrawableSize));
}

@end
