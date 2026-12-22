//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRSDFLayer.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRPortalLayer.h"
#import "include/IPRColorMatrixFilter.h"
#import "include/IPRVibrantColorMatrixFilter.h"
#include <cmath>
#include <algorithm>

static IPRSDFLayer *highlightField() {
    IPRSDFLayer *field = [IPRSDFLayer new];
    field.frame = CGRectMake(0, 0, 128, 128);
    [field addSublayer:IPRMakeSDFElement(CGRectMake(16, 16, 96, 96), 48, IPRCornerCurveCircular)];
    return field;
}

// Default highlight configuration with both lights from above (angle 0).
static IPRSDFKeyFillHighlightEffect *highlightFromAbove() {
    IPRSDFKeyFillHighlightEffect *effect = [IPRSDFKeyFillHighlightEffect new];
    effect.keyAngle = 0;
    effect.fillAngle = 0;
    return effect;
}

@interface IPRKeyFillHighlightTests : XCTestCase
@end

@implementation IPRKeyFillHighlightTests

- (void)testBoundedPortalHighlightMatchesFullDomain {
    IPR_REQUIRE_METAL();
    for (CGFloat scale : {1.0, 2.0}) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 200, 180);
        CGImageRef image = IPRCreateTestImage(200, 180, IPRTestImageChecker, 12);
        root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        CGImageRelease(image);
        IPRSDFLayer *source = highlightField();
        source.effect = highlightFromAbove();
        // Root placement is deliberately different from the replay destination.
        source.position = CGPointMake(900, 700);
        // The portal's replay is the coverage of an ordinary layer drawing a vibrant matrix.
        IPRLayer *panel = [IPRLayer new];
        panel.frame = CGRectMake(30.25, 20.75, 128, 128);
        [root addSublayer:panel];
        IPRPortalLayer *portal = [IPRPortalLayer new];
        portal.frame = panel.bounds;
        portal.sourceLayer = source;
        [panel addSublayer:portal];
        IPRVibrantColorMatrixFilter *vibrant = [IPRVibrantColorMatrixFilter new];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:scale];
        panel.filters = @[ vibrant ];
        portal.filters = @[[IPRColorMatrixFilter new]];
        [harness render];
        NSData *reference = [[harness.output readback] copy];
        portal.filters = @[];
        [harness render];
        NSData *actual = [harness.output readback];
        XCTAssertEqual(reference.length, actual.length);
        const auto *a = static_cast<const uint8_t *>(reference.bytes);
        const auto *b = static_cast<const uint8_t *>(actual.bytes);
        int maximum = 0;
        for (NSUInteger i = 0; i < reference.length; ++i) {
            maximum = std::max(maximum, std::abs(int(a[i]) - int(b[i])));
        }
        XCTAssertLessThanOrEqual(maximum, 1, @"scale=%g", scale);
    }
}

- (void)testIdentityVibrantHighlightDoesNotPaintWhite {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 128);
    CGImageRef image = IPRCreateTestImage(128, 128, IPRTestImageChecker, 16);
    root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    CGImageRelease(image);
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness render];
    NSData *before = [[harness.output readback] copy];
    IPRLayer *overlay = [IPRLayer new];
    overlay.frame = root.bounds;
    IPRSDFLayer *highlight = highlightField();
    highlight.effect = highlightFromAbove();
    [overlay addSublayer:highlight];
    IPRVibrantColorMatrixFilter *vibrant = [IPRVibrantColorMatrixFilter new];
    vibrant.clampLimit = 1;
    overlay.filters = @[vibrant];
    [root addSublayer:overlay];
    [harness render];
    NSData *after = [harness.output readback];
    const uint8_t *a = (const uint8_t *)before.bytes;
    const uint8_t *b = (const uint8_t *)after.bytes;
    for (NSUInteger i = 0; i < before.length; ++i) {
        XCTAssertLessThanOrEqual(std::abs((int)a[i] - (int)b[i]), 1);
    }
}

@end
