//
//  Created by ktiays on 2026/9/19.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRGlassForegroundFilter.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRColorMatrixFilter.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#include <cmath>

@interface IPRGlassForegroundTests : XCTestCase
@end

@implementation IPRGlassForegroundTests

static IPRSDFLayer *foregroundShape(void) {
    IPRSDFLayer *shape = [IPRSDFLayer new];
    shape.frame = CGRectMake(0, 0, 64, 128);
    shape.effect = [IPRSDFOutputEffect new];
    shape.compositesInParent = NO;
    [shape addSublayer:IPRMakeSDFElement(CGRectMake(8, 8, 48, 112), 0, IPRCornerCurveCircular)];
    return shape;
}

/// A foreground with every key set: no refraction and no aberration, step profiles (zero heights), and
/// the edge ramp from -14 (opacity 1) to 0 (opacity 0); the tests set what they exercise.
static IPRGlassForegroundFilter *foregroundFilter(IPRSDFLayer *shape) {
    IPRGlassForegroundFilter *filter = [IPRGlassForegroundFilter new];
    filter.shape = shape;
    filter.refractionAmount = 0;
    filter.refractionHeight = 0;
    filter.refractionOffset = 0;
    filter.refractionAngle = 0;
    filter.aberrationAmount = 0;
    filter.aberrationHeight = 0;
    filter.aberrationOffset = 0;
    filter.aberrationAngle = 0;
    filter.edgeStart = -14;
    filter.edgeEnd = 0;
    filter.edgeOpacityStart = 1;
    filter.edgeOpacityEnd = 0;
    return filter;
}

static IPRLayer *foregroundInput(void) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = CGRectMake(0, 0, 64, 128);
    const simd_float4 black = {0, 0, 0, 0.25};
    const simd_float4 white = {0.75, 0.75, 0.75, 0.75};
    layer.content = [[IPRQuadrantContent alloc] initWithPixelSize:layer.bounds.size
        topLeft:black topRight:white bottomLeft:black bottomRight:white];
    return layer;
}

- (void)testFiveSampleWeightsAndMeanAlphaAtMultipleScales {
    IPR_REQUIRE_METAL();
    for (NSNumber *scale in @[@1, @2, @3]) {
        IPRLayer *layer = foregroundInput();
        IPRSDFLayer *shape = foregroundShape();
        [layer addSublayer:shape];
        IPRGlassForegroundFilter *filter = foregroundFilter(shape);
        // On the left edge normal (-1, 0), angle pi/2 disperses radially (horizontally) in point space.
        // At x = 28 (4 pt left of the black/white split at x = 32), amount 10 places taps
        // {-1, -0.5} on white and {0, +0.5, +1} on black at every render scale.
        filter.aberrationAmount = 10;
        filter.aberrationOffset = 40;
        filter.aberrationAngle = M_PI_2;
        filter.edgeOpacityStart = 0;
        layer.filters = @[filter];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:layer renderScale:scale.doubleValue];
        harness.output.pixelFormat = MTLPixelFormatRGBA16Float;
        IPRTestOutput *output = [harness render];
        const float alpha = (3 * 0.25f + 2 * 0.75f) / 5.0f;
        const simd_float4 expected = {0, alpha * 0.25f, alpha, alpha};
        const NSUInteger x = 28 * scale.unsignedIntegerValue;
        const NSUInteger y = 64 * scale.unsignedIntegerValue;
        IPRAssertPixel(output, x, y, expected, .003);
        NSUInteger frames = output.frameCount;
        filter.aberrationAmount = 0;
        [harness.renderer renderIfNeeded];
        XCTAssertEqual(output.frameCount, frames + 1);
        IPRAssertPixel(output, x, y, ((simd_float4){0, 0, 0, .25}), .003);
        filter.refractionOffset = 40;
        filter.refractionAmount = -6;
        [harness render];
        IPRAssertPixel(output, x, y, ((simd_float4){.75, .75, .75, .75}), .003);
        filter.refractionAmount = 0;
        filter.aberrationAmount = -10;
        [harness render];
        IPRAssertPixel(output, x, y, ((simd_float4){alpha, alpha * 0.25f, 0, alpha}), .003);
        // Rotating dispersion to angle 0 aligns it tangentially (parallel to the vertical split), returning black.
        filter.aberrationAngle = 0;
        [harness render];
        IPRAssertPixel(output, x, y, ((simd_float4){0, 0, 0, .25}), .003);
    }
}

- (void)testFalloffBoundaryAndRasterField {
    IPR_REQUIRE_METAL();
    IPRLayer *layer = foregroundInput();
    IPRSDFLayer *shape = foregroundShape();
    [layer addSublayer:shape];
    IPRGlassForegroundFilter *filter = foregroundFilter(shape);
    filter.edgeOpacityStart = 0;
    filter.aberrationAmount = 10;
    filter.aberrationAngle = M_PI_2;
    // The pixel lies 20.5 points inside the shape; test just above and below that depth cutoff.
    filter.aberrationOffset = 20.55;
    layer.filters = @[filter];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:layer renderScale:1];
    IPRTestOutput *output = [harness render];
    const float alpha = (3 * .25f + 2 * .75f) / 5.0f;
    const simd_float4 dispersed = {0, alpha * 0.25f, alpha, alpha};
    IPRAssertPixel(output, 28, 64, dispersed, .005);
    filter.aberrationOffset = 20.45;
    [harness render];
    IPRAssertPixel(output, 28, 64, ((simd_float4){0, 0, 0, .25}), .005);
    filter.aberrationAmount = 0;
    filter.refractionAmount = -12;
    filter.refractionOffset = 19;
    filter.refractionHeight = 6;
    [harness render];
    IPRAssertPixel(output, 28, 64, ((simd_float4){.75, .75, .75, .75}), .005);
    filter.refractionHeight = 3;
    [harness render];
    IPRAssertPixel(output, 28, 64, ((simd_float4){0, 0, 0, .25}), .005);
    filter.refractionAmount = 0;
    filter.aberrationAmount = 10;
    filter.aberrationOffset = 40;
    // An identity filter on the shape receives its field as a surface.
    shape.filters = @[[IPRIdentityFilter new]];
    [harness render];
    IPRAssertPixel(output, 28, 64, dispersed, .005);
}

- (void)testEdgeMaskEmptyShapeAndShapeInvalidation {
    IPR_REQUIRE_METAL();
    IPRLayer *layer = [IPRLayer new];
    layer.frame = CGRectMake(0, 0, 64, 128);
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:layer.bounds.size color:IPRWhite];
    IPRSDFLayer *shape = [IPRSDFLayer new];
    shape.frame = CGRectMake(0, 0, 64, 128);
    shape.effect = [IPRSDFOutputEffect new];
    shape.compositesInParent = NO;
    IPRSDFElementLayer *element = IPRMakeSDFElement(CGRectMake(8, 8, 48, 112), 0, IPRCornerCurveCircular);
    [shape addSublayer:element];
    [layer addSublayer:shape];
    IPRGlassForegroundFilter *filter = foregroundFilter(shape);
    layer.filters = @[filter];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:layer renderScale:1];
    IPRTestOutput *output = [harness render];
    IPRAssertPixel(output, 4, 64, IPRClear, .003);
    IPRAssertPixel(output, 28, 64, IPRClear, .003);
    const float edge = 1 - 6.5f / 14;
    IPRAssertPixel(output, 14, 64, ((simd_float4){edge, edge, edge, edge}), .005);
    filter.edgeOpacityStart = 0;
    [harness render];
    IPRAssertPixel(output, 28, 64, IPRWhite, .003);
    NSUInteger frames = output.frameCount;
    element.frame = CGRectMake(40, 8, 16, 112);
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 1);
    IPRAssertPixel(output, 28, 64, IPRClear, .003);
    [element removeFromSuperlayer];
    [harness render];
    IPRAssertPixel(output, 48, 64, IPRClear, .003);
}

- (void)testBackdropSamplesEarlierContentAndPreservesInterior {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 128);
    [root addSublayer:foregroundInput()];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(16, 0, 32, 128);
    // Clipped to the 64 x 128 point target, the capture margin makes the source surface 64 x 128.
    backdrop.marginWidth = 48;
    IPRSDFLayer *shape = foregroundShape();
    shape.frame = CGRectMake(-16, 0, 64, 128);
    [backdrop addSublayer:shape];
    IPRGlassForegroundFilter *filter = foregroundFilter(shape);
    filter.aberrationAmount = 10;
    filter.aberrationAngle = M_PI_2;
    filter.aberrationOffset = 40;
    filter.edgeStart = -28;
    IPRIdentityFilter *capture = [IPRIdentityFilter new];
    backdrop.filters = @[capture, filter];
    [root addSublayer:backdrop];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *output = [harness render];
    XCTAssertGreaterThanOrEqual(CGRectGetWidth(capture.capturedInput.frame), 52);
    simd_float4 dispersed = [output pixelAtX:28 y:64];
    XCTAssertGreaterThan(dispersed.z, dispersed.y + .02);
    XCTAssertGreaterThan(dispersed.z, dispersed.x + .02);
    filter.aberrationAmount = 0;
    [harness render];
    simd_float4 neutral = [output pixelAtX:28 y:64];
    XCTAssertEqualWithAccuracy(neutral.x, neutral.z, .003);
    // Later content remains above the foreground rather than entering its input.
    IPRLayer *cover = [IPRLayer new];
    cover.frame = CGRectMake(24, 60, 8, 8);
    cover.content = [[IPRSolidColorContent alloc] initWithPixelSize:cover.bounds.size color:IPRGreen];
    [root addSublayer:cover];
    [harness render];
    IPRAssertPixel(output, 28, 64, IPRGreen, .003);
}

// Dispersion operates in isotropic point space regardless of source surface aspect ratio (64 x 128).
// White above y = 64 and black below; on the left edge (normal (-1, 0)), angle 0 aligns dispersion
// tangentially along (0, -1). At y = 62 (2 pt above the split), amount 5 places taps
// {-1, -0.5} on black (below y = 64) and {0, +0.5, +1} on white (above y = 64).
- (void)testVerticalDispersionIsIsotropicInPointSpace {
    IPR_REQUIRE_METAL();
    for (NSNumber *scale in @[@1, @2]) {
        IPRLayer *layer = [IPRLayer new];
        layer.frame = CGRectMake(0, 0, 64, 128);
        const simd_float4 white = {0.75, 0.75, 0.75, 0.75};
        const simd_float4 black = {0, 0, 0, 0.25};
        layer.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(64 * scale.doubleValue, 128 * scale.doubleValue)
            topLeft:white topRight:white bottomLeft:black bottomRight:black];
        IPRSDFLayer *shape = foregroundShape();
        [layer addSublayer:shape];
        IPRGlassForegroundFilter *filter = foregroundFilter(shape);
        filter.aberrationAmount = 5;
        filter.aberrationAngle = 0;
        filter.aberrationOffset = 40;
        filter.edgeOpacityStart = 0;
        layer.filters = @[filter];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:layer renderScale:scale.doubleValue];
        harness.output.pixelFormat = MTLPixelFormatRGBA16Float;
        IPRTestOutput *output = [harness render];
        const float alpha = (3 * .75f + 2 * .25f) / 5.0f;
        IPRAssertPixel(
            output,
            12 * scale.unsignedIntegerValue,
            62 * scale.unsignedIntegerValue,
            ((simd_float4){alpha, alpha * 0.75f, 0, alpha}),
            .003
        );
    }
}

// Members of a backdrop group read one source surface over the union of their rects. Because
// dispersion is projected isotropically in point space, resizing the group union leaves the
// refracted/dispersed result invariant.
- (void)testGroupUnionPreservesPointSpaceDispersion {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 128);
    [root addSublayer:foregroundInput()];
    IPRBackdropLayer *lens = [IPRBackdropLayer new];
    lens.frame = CGRectMake(0, 0, 64, 128);
    lens.groupName = @"lens";
    IPRSDFLayer *shape = foregroundShape();
    [lens addSublayer:shape];
    IPRGlassForegroundFilter *filter = foregroundFilter(shape);
    filter.aberrationAmount = 10;
    filter.aberrationAngle = M_PI_2;
    filter.aberrationOffset = 40;
    filter.edgeOpacityStart = 0;
    lens.filters = @[filter];
    [root addSublayer:lens];
    IPRBackdropLayer *member = [IPRBackdropLayer new];
    member.frame = CGRectMake(60, 0, 4, 8);
    member.groupName = @"lens";
    [root addSublayer:member];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    harness.output.pixelFormat = MTLPixelFormatRGBA16Float;
    [harness.renderer _setRecordsFrameMetrics:YES];
    const float alpha = (3 * .25f + 2 * .75f) / 5.0f;
    const simd_float4 expected = {0, alpha * 0.25f, alpha, alpha + .25f * (1 - alpha)};
    for (int frame = 0; frame < 3; ++frame) {
        [harness render];
    }
    IPRAssertPixel(harness.output, 28, 64, expected, .003);
    // Widening the group union to 128 x 128 points keeps the identical point-space dispersion.
    member.frame = CGRectMake(100, 0, 8, 8);
    [harness render];
    IPRAssertPixel(harness.output, 28, 64, expected, .003);
}

// The group's union does not depend on how the renderer splits draw lists: a member inside a
// filtered container shares the frame's capture target while producing the same dispersion.
- (void)testGroupUnionSpansDrawLists {
    IPR_REQUIRE_METAL();
    for (int nested = 0; nested < 2; ++nested) {
        for (int memberFirst = 0; memberFirst < 2; ++memberFirst) {
            IPRLayer *root = [IPRLayer new];
            root.frame = CGRectMake(0, 0, 128, 128);
            [root addSublayer:foregroundInput()];
            IPRBackdropLayer *lens = [IPRBackdropLayer new];
            lens.frame = CGRectMake(0, 0, 64, 128);
            lens.groupName = @"lens";
            IPRSDFLayer *shape = foregroundShape();
            [lens addSublayer:shape];
            IPRGlassForegroundFilter *filter = foregroundFilter(shape);
            filter.aberrationAmount = 10;
            filter.aberrationAngle = M_PI_2;
            filter.aberrationOffset = 40;
            filter.edgeOpacityStart = 0;
            lens.filters = @[filter];
            IPRBackdropLayer *member = [IPRBackdropLayer new];
            member.groupName = @"lens";
            IPRLayer *memberLayer = member;
            if (nested) {
                IPRLayer *container = [IPRLayer new];
                container.frame = CGRectMake(96, 0, 16, 16);
                IPRColorMatrix matrix = IPRColorMatrixIdentity;
                matrix.m11 = .5f;
                IPRColorMatrixFilter *dim = [IPRColorMatrixFilter new];
                dim.colorMatrix = matrix;
                container.filters = @[dim];
                member.frame = CGRectMake(4, 0, 8, 8);
                [container addSublayer:member];
                memberLayer = container;
            } else {
                member.frame = CGRectMake(100, 0, 8, 8);
            }
            if (memberFirst) {
                [root addSublayer:memberLayer];
                [root addSublayer:lens];
            } else {
                [root addSublayer:lens];
                [root addSublayer:memberLayer];
            }
            IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
            harness.output.pixelFormat = MTLPixelFormatRGBA16Float;
            [harness render];
            const float alpha = (3 * .25f + 2 * .75f) / 5.0f;
            IPRAssertPixel(
                harness.output,
                28,
                64,
                ((simd_float4){0, alpha * 0.25f, alpha, alpha + .25f * (1 - alpha)}),
                .003
            );
        }
    }
}

@end
