//
//  Created by ktiays on 2026/10/2.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRPath.h"
#import "include/IPRShapeLayer.h"
#include "Metal/LayerRenderer.h"

/// Opaque drawing: a `Plain` composite instance
/// whose source alpha and opacity are 1 draws without blending, and the bytes are those of blended
/// drawing (source-over of an alpha-1 source is the source). Every case is compared byte for byte
/// with drawing every composite through the blended general variant.
@interface IPROpaqueDrawingTests : XCTestCase
@end

@implementation IPROpaqueDrawingTests

/// A filled rectangle, drawn from its color (a solid fill).
static IPRShapeLayer *solid(CGRect frame, simd_float4 color) {
    IPRShapeLayer *shape = [IPRShapeLayer new];
    shape.frame = frame;
    shape.path = [IPRPath pathWithRect:CGRectMake(0, 0, frame.size.width, frame.size.height)];
    shape.fillColor = IPRTestColor(color);
    return shape;
}

/// A CGImage of `width` x `height` with the given alpha info, every pixel opaque.
static CGImageRef opaqueImage(size_t width, size_t height, CGImageAlphaInfo alpha) {
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(nullptr, width, height, 8, width * 4, space, (CGBitmapInfo)alpha);
    CGColorSpaceRelease(space);
    CGContextSetRGBFillColor(context, 0.2, 0.6, 0.9, 1);
    CGContextFillRect(context, CGRectMake(0, 0, width, height));
    CGContextSetRGBFillColor(context, 0.9, 0.3, 0.1, 1);
    CGContextFillRect(context, CGRectMake(0, 0, width / 2, height));
    CGImageRef image = CGBitmapContextCreateImage(context);
    CGContextRelease(context);
    return image;
}

static ipr::FrameMetrics renderMetrics(IPRLayer *root, CGFloat scale) {
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:scale];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness render];
    return [harness.renderer _lastFrameMetrics];
}

static void assertMatchesBlending(IPRLayer *root, CGFloat scale) {
    for (const MTLPixelFormat format : {MTLPixelFormatBGRA8Unorm, MTLPixelFormatRGBA16Unorm}) {
        const auto comparison = IPRCompareCompositeVariants(root, scale, format);
        XCTAssertTrue(comparison.equal(), @"format %lu: %zu pixels differ from blended drawing, first (%zu, %zu)",
            (unsigned long)format, comparison.differingPixels, comparison.firstX, comparison.firstY);
    }
}

// Opaque solid fills draw unblended; a translucent fill, a fill at opacity below 1 and a
// destination-out entry after them stay blended, and destination-out still erases what the
// unblended fill wrote.
- (void)testOpaqueSolidFillsDrawUnblendedAndMatchBlending {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 64);
    [root addSublayer:solid(CGRectMake(0, 0, 96, 64), IPRGreen)];
    [root addSublayer:solid(CGRectMake(8, 8, 40, 24), simd_make_float4(0.5, 0, 0, 0.5))];
    IPRShapeLayer *faded = solid(CGRectMake(40, 20, 40, 30), IPRRed);
    faded.opacity = 0.5;
    [root addSublayer:faded];
    [root addSublayer:solid(CGRectMake(60, 4, 30, 20), simd_make_float4(0, 0, 1, 1))];
    IPRShapeLayer *eraser = solid(CGRectMake(64, 8, 12, 12), IPRRed);
    eraser.compositingMode = IPRCompositingModeDestinationOut;
    [root addSublayer:eraser];
    const auto metrics = renderMetrics(root, 2);
    XCTAssertGreaterThanOrEqual(metrics.opaqueInstances, 2u, @"the opaque fills");
    XCTAssertGreaterThanOrEqual(metrics.blendedInstances, 3u, @"translucent, faded and destination-out");
    XCTAssertGreaterThan(metrics.opaqueShadedPixels, 0u);
    assertMatchesBlending(root, 2);
}

// Nothing that writes a fragment with alpha below 1 is drawn unblended.
- (void)testTranslucentAndFadedEntriesStayBlended {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:solid(CGRectMake(0, 0, 64, 64), simd_make_float4(0, 0.4, 0, 0.4))];
    IPRShapeLayer *faded = solid(CGRectMake(8, 8, 32, 32), IPRRed);
    faded.opacity = 0.99;
    [root addSublayer:faded];
    const auto metrics = renderMetrics(root, 2);
    XCTAssertEqual(metrics.opaqueInstances, 0u);
    XCTAssertGreaterThan(metrics.blendedInstances, 0u);
}

// A rounded-clipped opaque fill is split: its clip-free interior draws unblended, its corner and
// edge pieces blend, and the composed result is the unsplit blended draw.
- (void)testInteriorOfARoundedOpaqueFillIsUnblended {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 96);
    [root addSublayer:solid(CGRectMake(0, 0, 128, 96), simd_make_float4(0.1, 0.1, 0.1, 1))];
    IPRLayer *card = [IPRLayer new];
    card.frame = CGRectMake(10, 10, 100, 70);
    card.cornerRadius = 12;
    card.clipToBounds = YES;
    [card addSublayer:solid(CGRectMake(0, 0, 100, 70), IPRGreen)];
    [root addSublayer:card];
    const auto metrics = renderMetrics(root, 3);
    XCTAssertGreaterThanOrEqual(metrics.opaqueInstances, 2u, @"the background and the card's interior");
    XCTAssertGreaterThan(metrics.blendedInstances, 0u, @"the card's corner and edge pieces");
    assertMatchesBlending(root, 3);
}

// An image without an alpha channel, drawn at its pixel size, is opaque; one with an alpha
// channel is not, even when every pixel happens to be opaque (the source states it, not the pixels
// alone).
- (void)testOpacityOfImagesFollowsTheSourceAndItsPixels {
    IPR_REQUIRE_METAL();
    uint64_t opaque[2];
    for (int alpha = 0; alpha < 2; ++alpha) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 64, 48);
        IPRLayer *picture = [IPRLayer new];
        picture.frame = root.frame;
        CGImageRef image = opaqueImage(64, 48, alpha ? kCGImageAlphaPremultipliedLast : kCGImageAlphaNoneSkipLast);
        picture.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        CGImageRelease(image);
        [root addSublayer:picture];
        opaque[alpha] = renderMetrics(root, 1).opaqueInstances;
        assertMatchesBlending(root, 1);
    }
    XCTAssertEqual(opaque[0], 1u, @"no alpha channel: drawn unblended");
    XCTAssertEqual(opaque[1], 0u, @"an alpha channel: blended");
}

// An edge-antialiased fill at a fractional frame: the pieces that evaluate edge coverage blend; the
// composed result is the blended draw's.
- (void)testEdgeAntialiasedPiecesStayBlended {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 72);
    IPRShapeLayer *fill = solid(CGRectMake(5.25, 3.5, 60.5, 40.25), IPRGreen);
    fill.allowsEdgeAntialiasing = YES;
    [root addSublayer:fill];
    const auto metrics = renderMetrics(root, 2);
    XCTAssertGreaterThan(metrics.blendedInstances, 0u, @"the antialiased edges blend");
    assertMatchesBlending(root, 2);
}

// An opaque image drawn magnified, minified (above the mipmap threshold, still from the atlas) and
// at a fractional frame: wherever the opacity claim is made, the bytes are the blended draw's.
- (void)testOpaqueImagesAtOtherSizesMatchBlending {
    IPR_REQUIRE_METAL();
    struct Case { const char *name; CGRect frame; uint64_t opaque; };
    const Case cases[] = {
        {"magnified", CGRectMake(4, 4, 96, 72), 1},
        {"minified", CGRectMake(4, 4, 48, 36), 1},
        {"fractional", CGRectMake(4.3, 3.6, 50.5, 37.25), 1},
    };
    for (const auto &item : cases) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 112, 84);
        [root addSublayer:solid(root.frame, simd_make_float4(0.1, 0.1, 0.1, 1))];
        IPRLayer *picture = [IPRLayer new];
        picture.frame = item.frame;
        CGImageRef image = opaqueImage(64, 48, kCGImageAlphaNoneSkipLast);
        picture.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        CGImageRelease(image);
        [root addSublayer:picture];
        const auto metrics = renderMetrics(root, 2);
        XCTAssertEqual(metrics.opaqueInstances, 1 + item.opaque, @"%s: the background and the image", item.name);
        assertMatchesBlending(root, 2);
    }
}

@end
