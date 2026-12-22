//
//  Created by ktiays on 2026/9/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRPath.h"
#import "include/IPRShapeLayer.h"
#import "include/IPRLayerImageContent.h"
#include <vector>

static IPRPath *atlasTestPath(CGFloat side) {
    IPRPath *path = [IPRPath new];
    [path moveToPoint:CGPointMake(side / 2, 0)];
    [path addCurveToPoint:CGPointMake(side, side / 2) controlPoint1:CGPointMake(side * 0.8, 0) controlPoint2:CGPointMake(side, side * 0.2)];
    [path addCurveToPoint:CGPointMake(side / 2, side) controlPoint1:CGPointMake(side, side * 0.8) controlPoint2:CGPointMake(side * 0.8, side)];
    [path addLineToPoint:CGPointMake(0, side / 2)];
    [path closeSubpath];
    return path;
}

static IPRShapeLayer *atlasTestShape(CGRect frame, NSUInteger index) {
    IPRShapeLayer *shape = [IPRShapeLayer new];
    shape.frame = frame;
    shape.path = atlasTestPath(frame.size.width);
    shape.fills = YES;
    shape.fillColor = IPRColorMake(0.1 + 0.04 * (index % 20), 0.3, 0.9 - 0.03 * (index % 20), 1);
    return shape;
}

/// A grid of shapes; `sides[i]` is the side of shape `i`, 0 leaves the cell empty. The shapes are
/// appended to `shapes` when it is given.
static IPRLayer *atlasTestScene(const std::vector<CGFloat> &sides, NSMutableArray<IPRShapeLayer *> *shapes = nil) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 320, 420);
    for (NSUInteger index = 0; index < sides.size(); ++index) {
        if (sides[index] > 0) {
            IPRShapeLayer *shape = atlasTestShape(CGRectMake(4 + (index % 8) * 40, 4 + (index / 8) * 40, sides[index], sides[index]), index);
            [root addSublayer:shape];
            [shapes addObject:shape];
        }
    }
    return root;
}

@interface IPRAtlasTests : XCTestCase
@end

@implementation IPRAtlasTests

// Two contents with contrasting colors share an atlas. Neither may bleed into the other at 1:1,
// under 2x magnification, or at a sub-pixel position.
- (void)_renderRed:(CGRect)redFrame blue:(CGRect)blueFrame check:(void (^)(IPRTestOutput *))check {
    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 64, 64);

    IPRLayer *red = [[IPRLayer alloc] init];
    red.frame = redFrame;
    red.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(8, 8) color:IPRRed];
    [root addSublayer:red];

    IPRLayer *blue = [[IPRLayer alloc] init];
    blue.frame = blueFrame;
    blue.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(8, 8) color:IPRBlue];
    [root addSublayer:blue];

    check([[IPRTestHarness harnessWithLayer:root renderScale:1] render]);
}

- (void)testAtlasSlotsDoNotBleedAcrossScaleAndPixelPhase {
    IPR_REQUIRE_METAL();
    [self _renderRed:CGRectMake(0, 0, 8, 8) blue:CGRectMake(20, 0, 8, 8) check:^(IPRTestOutput *output) {
        for (NSUInteger x = 0; x < 8; ++x) {
            IPRAssertPixel(output, x, 4, IPRRed, 0.02f);
        }
        for (NSUInteger x = 20; x < 28; ++x) {
            IPRAssertPixel(output, x, 4, IPRBlue, 0.02f);
        }
    }];
    [self _renderRed:CGRectMake(0, 0, 16, 16) blue:CGRectMake(20, 0, 16, 16) check:^(IPRTestOutput *output) {
        for (NSUInteger y = 0; y < 16; ++y) {
            for (NSUInteger x = 0; x < 16; ++x) {
                IPRAssertPixel(output, x, y, IPRRed, 0.02f);
            }
        }
        for (NSUInteger y = 0; y < 16; ++y) {
            for (NSUInteger x = 20; x < 36; ++x) {
                IPRAssertPixel(output, x, y, IPRBlue, 0.02f);
            }
        }
    }];
    [self _renderRed:CGRectMake(10.5, 0, 8, 8) blue:CGRectMake(30.5, 0, 8, 8) check:^(IPRTestOutput *output) {
        for (NSUInteger x = 0; x < 64; ++x) {
            simd_float4 p = [output pixelAtX:x y:4];
            XCTAssertTrue(IPRPixelEquals(p, IPRRed, 0.02f) || IPRPixelEquals(p, IPRBlue, 0.02f) || IPRPixelEquals(p, IPRClear, 0.02f),
                          @"column %lu has a mixed color (%.3f, %.3f, %.3f, %.3f)", (unsigned long)x, p.x, p.y, p.z, p.w);
        }
        IPRAssertPixel(output, 11, 4, IPRRed, 0.02f);
        IPRAssertPixel(output, 17, 4, IPRRed, 0.02f);
        IPRAssertPixel(output, 31, 4, IPRBlue, 0.02f);
    }];
}

// Resizing, adding and removing contents re-rasterizes only what changed; the result equals a
// fresh renderer's, whose atlas was packed from scratch.
- (void)testChangesRasterizeOnlyTheChangedSlotsAndMatchAFreshAtlas {
    IPR_REQUIRE_METAL();
    std::vector<CGFloat> sides(24, 30);
    NSMutableArray<IPRShapeLayer *> *shapes = [NSMutableArray array];
    IPRLayer *root = atlasTestScene(sides, shapes);
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 24u);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 0u);

    for (int frame = 0; frame < 12; ++frame) {
        const CGFloat side = 30 + 3 * (frame % 4);
        shapes[0].frame = CGRectMake(4, 4, side, side);
        shapes[0].path = atlasTestPath(side);
        [harness render];
        const auto metrics = [harness.renderer _lastFrameMetrics];
        XCTAssertEqual(metrics.atlasRasterAttempts, 1u, @"frame %d re-rasterizes only the resized shape", frame);
        XCTAssertEqual(metrics.atlasRebuilds, 0u, @"frame %d keeps the atlas", frame);
    }
    sides[0] = 30 + 3 * (11 % 4);

    [root addSublayer:atlasTestShape(CGRectMake(4 + (24 % 8) * 40, 4 + (24 / 8) * 40, 34, 34), 24)];
    sides.push_back(34);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 1u, @"an added content is the only raster");

    [shapes[5] removeFromSuperlayer];
    sides[5] = 0;
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 0u, @"a removal rasterizes nothing");

    shapes[7].frame = CGRectMake(4 + 7 * 40, 4, 36, 36);
    shapes[7].path = atlasTestPath(36);
    sides[7] = 36;
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 1u, @"a resize reuses the freed space");

    // Enough new contents that the atlas grows: the kept slots are copied, not rasterized again.
    for (NSUInteger index = 25; index < 73; ++index) {
        [root addSublayer:atlasTestShape(CGRectMake(4 + (index % 8) * 40, 4 + (index / 8) * 40, 38, 38), index)];
        sides.push_back(38);
    }
    [harness render];
    const auto grown = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(grown.atlasRasterAttempts, 48u, @"only the added contents are rasterized");
    XCTAssertEqual(grown.atlasRebuilds, 0u);
    XCTAssertGreaterThanOrEqual(grown.textureAllocations, 1u, @"the atlas grew into a new texture");

    NSData *incremental = [[harness.output readback] copy];
    IPRTestHarness *fresh = [IPRTestHarness harnessWithLayer:atlasTestScene(sides) renderScale:2];
    XCTAssertEqualObjects(incremental, [[fresh render] readback], @"the incremental atlas draws what a fresh atlas draws");
}

// A content that fails to render is excluded rather than drawn from a stale or undefined slot.
- (void)testFailingContentIsNotDrawn {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 16, 16);
    IPRSolidColorContent *content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 16) color:IPRRed];
    root.content = content;
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRAssertPixel([harness render], 8, 8, IPRRed, 0.02f);

    content.failRendering = YES;
    [root setNeedsRedraw];
    root.content = nil;
    root.content = content;   // dirty again
    IPRAssertPixel([harness render], 8, 8, IPRClear, 0.02f);
}

// MARK: - Attachment

/// A shape and an image under `left` (or `right` with `moved`), in a 160 × 120 root.
static IPRLayer *attachmentScene(bool moved, IPRShapeLayer **shape, IPRLayer **image, IPRLayer **left, IPRLayer **right) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 160, 120);
    *left = [IPRLayer new];
    (*left).frame = CGRectMake(0, 0, 80, 120);
    *right = [IPRLayer new];
    (*right).frame = CGRectMake(80, 0, 80, 120);
    [root addSublayer:*left];
    [root addSublayer:*right];
    *shape = atlasTestShape(CGRectMake(10, 10, 40, 40), 3);
    *image = [IPRLayer new];
    (*image).frame = CGRectMake(10, 60, 40, 40);
    CGImageRef cgImage = IPRCreateTestImage(80, 80, IPRTestImageGradient);
    (*image).content = [[IPRLayerImageContent alloc] initWithCGImage:cgImage];
    CGImageRelease(cgImage);
    IPRLayer *parent = moved ? *right : *left;
    [parent addSublayer:*shape];
    [parent addSublayer:*image];
    return root;
}

/// A layer moved to another parent keeps the raster its content was made from (the attachment no
/// longer discards it): nothing is rasterized or allocated, and the frame equals a fresh renderer's
/// of the moved scene byte for byte.
- (void)testReparentedContentKeepsItsRaster {
    IPR_REQUIRE_METAL();
    IPRShapeLayer *shape;
    IPRLayer *image, *left, *right;
    IPRLayer *root = attachmentScene(false, &shape, &image, &left, &right);
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    [harness render];
    [right addSublayer:shape];
    [right addSublayer:image];
    IPRTestOutput *moved = [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.atlasRasterAttempts, 0u, @"an unchanged content keeps its slot");
    XCTAssertEqual(metrics.textureAllocations, 0u);
    IPRShapeLayer *freshShape;
    IPRLayer *freshImage, *freshLeft, *freshRight;
    IPRTestOutput *fresh = [[IPRTestHarness harnessWithLayer:attachmentScene(true, &freshShape, &freshImage, &freshLeft, &freshRight) renderScale:2] render];
    XCTAssertEqualObjects(moved.readback, fresh.readback);
}

/// A layer moved into a renderer that holds no raster of it is rasterized there; one that changed
/// while in another renderer's tree is rasterized again when it returns; one that returns unchanged
/// to a renderer whose raster of it is current keeps it.
- (void)testContentMovedBetweenRenderersRasterizesWhereItsRasterIsNotCurrent {
    IPR_REQUIRE_METAL();
    IPRLayer *first = [IPRLayer new];
    first.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *second = [IPRLayer new];
    second.frame = CGRectMake(0, 0, 64, 64);
    IPRShapeLayer *shape = atlasTestShape(CGRectMake(8, 8, 40, 40), 5);
    [first addSublayer:shape];
    IPRTestHarness *one = [IPRTestHarness harnessWithLayer:first renderScale:2];
    IPRTestHarness *two = [IPRTestHarness harnessWithLayer:second renderScale:2];
    [one.renderer _setRecordsFrameMetrics:YES];
    [two.renderer _setRecordsFrameMetrics:YES];
    [one render];
    [two render];
    [second addSublayer:shape];
    [two render];
    XCTAssertEqual([two.renderer _lastFrameMetrics].atlasRasterAttempts, 1u, @"the second renderer holds no raster of it");
    shape.path = atlasTestPath(30);
    [two render];
    [first addSublayer:shape];
    [one render];
    XCTAssertEqual([one.renderer _lastFrameMetrics].atlasRasterAttempts, 1u, @"its path changed in the other tree");
    [second addSublayer:shape];
    [two render];
    XCTAssertEqual([two.renderer _lastFrameMetrics].atlasRasterAttempts, 0u, @"the second renderer's raster is current");
}

/// What a raster depends on besides its content's revision is part of the comparison: a shape's
/// path and its bounds change on the layer, an image's scale on the content. Each changed while the
/// layer was out of the tree is rasterized again when it returns, the unchanged one is not, and the
/// frame equals a fresh renderer's.
- (void)testContentChangedOutsideTheTreeRasterizesWhenItReturns {
    IPR_REQUIRE_METAL();
    const auto check = [&](NSString *name, void (^change)(IPRShapeLayer *, IPRLayer *)) {
        IPRShapeLayer *shape;
        IPRLayer *image, *left, *right;
        IPRLayer *root = attachmentScene(false, &shape, &image, &left, &right);
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
        [harness.renderer _setRecordsFrameMetrics:YES];
        [harness render];
        [harness render];
        // Out of the tree within one update, as a view moved between parents; across a frame the
        // atlas releases the slots of contents no draw requested.
        [shape removeFromSuperlayer];
        [image removeFromSuperlayer];
        change(shape, image);
        [right addSublayer:shape];
        [right addSublayer:image];
        IPRTestOutput *returned = [harness render];
        XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 1u, @"%@", name);
        IPRShapeLayer *freshShape;
        IPRLayer *freshImage, *freshLeft, *freshRight;
        IPRLayer *freshRoot = attachmentScene(true, &freshShape, &freshImage, &freshLeft, &freshRight);
        change(freshShape, freshImage);
        IPRTestOutput *fresh = [[IPRTestHarness harnessWithLayer:freshRoot renderScale:2] render];
        XCTAssertEqualObjects(returned.readback, fresh.readback, @"%@", name);
    };
    check(@"path", ^(IPRShapeLayer *shape, IPRLayer *) {
        shape.path = atlasTestPath(30);
    });
    check(@"bounds", ^(IPRShapeLayer *shape, IPRLayer *) {
        shape.bounds = CGRectMake(6, 4, 40, 40);
    });
    check(@"image scale", ^(IPRShapeLayer *, IPRLayer *image) {
        ((IPRLayerImageContent *)image.content).scale = 2;
    });
}

/// A raster is made at the renderer's scale; a container's mapping (a rectilinear transform) applies
/// when it is drawn. A shape moved under a scaled container keeps its raster, and the frame equals a
/// fresh renderer's of the moved scene byte for byte.
- (void)testContentMovedUnderAScaledContainerKeepsItsRaster {
    IPR_REQUIRE_METAL();
    const auto scene = [](bool moved, IPRShapeLayer **shape, IPRLayer **scaled) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 160, 120);
        IPRLayer *plain = [IPRLayer new];
        plain.frame = CGRectMake(0, 0, 80, 120);
        *scaled = [IPRLayer new];
        (*scaled).frame = CGRectMake(80, 0, 80, 120);
        (*scaled).transform = CATransform3DMakeScale(1.5, 1.5, 1);
        [root addSublayer:plain];
        [root addSublayer:*scaled];
        *shape = atlasTestShape(CGRectMake(10, 10, 40, 40), 7);
        [(moved ? *scaled : plain) addSublayer:*shape];
        return root;
    };
    IPRShapeLayer *shape;
    IPRLayer *scaled;
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:scene(false, &shape, &scaled) renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    [harness render];
    [scaled addSublayer:shape];
    IPRTestOutput *moved = [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 0u);
    IPRShapeLayer *freshShape;
    IPRLayer *freshScaled;
    IPRTestOutput *fresh = [[IPRTestHarness harnessWithLayer:scene(true, &freshShape, &freshScaled) renderScale:2] render];
    XCTAssertEqualObjects(moved.readback, fresh.readback);
}

/// An application's content draws through its own callback, which may read anything: it is
/// rasterized again whenever it joins the tree.
- (void)testExternalContentRasterizesAgainWhenReparented {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *left = [IPRLayer new];
    left.frame = CGRectMake(0, 0, 32, 64);
    IPRLayer *right = [IPRLayer new];
    right.frame = CGRectMake(32, 0, 32, 64);
    [root addSublayer:left];
    [root addSublayer:right];
    IPRLayer *quadrants = [IPRLayer new];
    quadrants.frame = CGRectMake(4, 4, 24, 24);
    quadrants.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(24, 24) topLeft:IPRRed topRight:IPRGreen bottomLeft:IPRBlue bottomRight:IPRWhite];
    [left addSublayer:quadrants];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 0u);
    [right addSublayer:quadrants];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 1u);
}

@end
