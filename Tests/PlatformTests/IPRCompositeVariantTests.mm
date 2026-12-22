//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRPath.h"
#import "include/IPRShapeLayer.h"
#include "Metal/LayerRenderer.h"

static IPRLayer *quadrants(CGRect frame) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(frame.size.width * 3, frame.size.height * 3)
                                                          topLeft:IPRRed
                                                         topRight:IPRGreen
                                                       bottomLeft:IPRBlue
                                                      bottomRight:simd_make_float4(0.5, 0.25, 0, 0.75)];
    return layer;
}

static IPRLayer *solid(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

static IPRLayer *roundedContainer(CGRect frame, CGFloat radius, IPRCornerCurve curve) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.cornerRadius = radius;
    layer.cornerCurve = curve;
    layer.clipToBounds = YES;
    return layer;
}

static IPRShapeLayer *filledRect(CGRect frame, simd_float4 color) {
    IPRShapeLayer *shape = [IPRShapeLayer new];
    shape.frame = frame;
    shape.path = [IPRPath pathWithRect:CGRectMake(0, 0, frame.size.width, frame.size.height)];
    shape.fillColor = IPRTestColor(color);
    return shape;
}

/// Entries of every coverage class: clips omitted over the whole quad, split quads, clips a
/// band keeps, nested circular and continuous clips, edge antialiasing, fractional placements and
/// translucency.
static IPRLayer *variantScene() {
    IPRLayer *root = solid(CGRectMake(0, 0, 200, 160), simd_make_float4(0.1, 0.2, 0.3, 1));
    IPRLayer *large = roundedContainer(CGRectMake(10.25, 8.5, 120, 90), 14, IPRCornerCurveContinuous);
    large.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(240, 180)
                                                          topLeft:IPRWhite
                                                         topRight:IPRGreen
                                                       bottomLeft:IPRBlue
                                                      bottomRight:IPRRed];
    [large addSublayer:quadrants(CGRectMake(-3.5, 5.25, 60, 40))];
    [large addSublayer:solid(CGRectMake(40, 30, 20, 20), simd_make_float4(0.5, 0, 0.5, 0.5))];
    IPRLayer *faded = quadrants(CGRectMake(70.3, 60.7, 60, 40));
    faded.opacity = 0.6;
    [large addSublayer:faded];
    [root addSublayer:large];

    IPRLayer *outer = roundedContainer(CGRectMake(130.5, 10, 60, 60), 9, IPRCornerCurveCircular);
    IPRLayer *inner = roundedContainer(CGRectMake(4.25, 6.75, 50, 50), 12, IPRCornerCurveContinuous);
    [inner addSublayer:quadrants(CGRectMake(-2, -2, 54, 30))];
    [inner addSublayer:solid(CGRectMake(15, 15, 20, 20), IPRWhite)];
    [outer addSublayer:inner];
    [root addSublayer:outer];

    IPRLayer *antialiased = quadrants(CGRectMake(20.3, 110.6, 50.2, 30.7));
    antialiased.allowsEdgeAntialiasing = YES;
    [root addSublayer:antialiased];
    IPRLayer *clippedAntialiased = roundedContainer(CGRectMake(90, 105, 90, 50), 10, IPRCornerCurveCircular);
    IPRLayer *edge = quadrants(CGRectMake(10.4, 5.2, 70.1, 40.3));
    edge.allowsEdgeAntialiasing = YES;
    edge.edgeAntialiasingMask = 0x5;
    [clippedAntialiased addSublayer:edge];
    [root addSublayer:clippedAntialiased];
    return root;
}

/// Filled rectangles, drawn from their color when solid fills are enabled: opaque and
/// translucent, clipped, projected, and under a translucent group.
static IPRLayer *solidFillScene() {
    IPRLayer *root = solid(CGRectMake(0, 0, 160, 120), simd_make_float4(0.9, 0.9, 0.8, 1));
    [root addSublayer:filledRect(CGRectMake(5.5, 5.25, 40, 30), simd_make_float4(0.2, 0.4, 0.8, 1))];
    [root addSublayer:filledRect(CGRectMake(30, 20, 50.5, 40), simd_make_float4(0.8, 0.1, 0.1, 0.5))];
    IPRLayer *clip = roundedContainer(CGRectMake(90, 10, 60, 50), 12, IPRCornerCurveContinuous);
    [clip addSublayer:filledRect(CGRectMake(-5, -5, 70, 60), simd_make_float4(0.1, 0.7, 0.3, 1))];
    [root addSublayer:clip];
    IPRShapeLayer *rotated = filledRect(CGRectMake(20, 70, 40, 30), simd_make_float4(0.6, 0.3, 0.9, 0.8));
    rotated.transform = CATransform3DMakeRotation(0.3, 0, 0, 1);
    [root addSublayer:rotated];
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(90, 70, 60, 40);
    group.opacity = 0.7;
    group.isolatesCompositing = YES;
    [group addSublayer:filledRect(CGRectMake(0, 0, 40, 30), simd_make_float4(1, 0.5, 0, 1))];
    [group addSublayer:filledRect(CGRectMake(20, 10, 40, 30), simd_make_float4(0, 0.5, 1, 1))];
    [root addSublayer:group];
    return root;
}

@interface IPRCompositeVariantTests : XCTestCase
@end

@implementation IPRCompositeVariantTests

- (IPRTextureReadback *)render:(IPRLayer *)root
                         scale:(CGFloat)scale
                        format:(MTLPixelFormat)format
                      variants:(BOOL)variants
                    solidFills:(BOOL)solidFills
                       metrics:(ipr::FrameMetrics *)metrics {
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:scale];
    harness.output.pixelFormat = format;
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness.renderer _cppRenderer].setCompositeVariantsEnabled(variants);
    [harness.renderer _cppRenderer].setSolidFillsEnabled(solidFills);
    id<MTLTexture> texture = [harness render].texture;
    if (metrics) {
        *metrics = [harness.renderer _lastFrameMetrics];
    }
    return [[IPRTextureReadback alloc] initWithTexture:texture device:harness.device];
}

// Variants, omitted clips and split quads write the bytes the general composite writes.
- (void)testVariantsAreByteIdenticalToTheGeneralComposite {
    IPR_REQUIRE_METAL();
    for (NSNumber *format in @[@(MTLPixelFormatBGRA8Unorm), @(MTLPixelFormatRGBA16Float)]) {
        for (NSNumber *scale in @[@1, @2, @3]) {
            IPRLayer *root = variantScene();
            ipr::FrameMetrics general;
            ipr::FrameMetrics specialized;
            IPRTextureReadback *expected = [self render:root scale:scale.doubleValue format:(MTLPixelFormat)format.unsignedIntegerValue
                                               variants:NO solidFills:NO metrics:&general];
            IPRTextureReadback *actual = [self render:root scale:scale.doubleValue format:(MTLPixelFormat)format.unsignedIntegerValue
                                             variants:YES solidFills:NO metrics:&specialized];
            const auto raw = ipr::testing::compareRaw(actual.imageView, expected.imageView);
            XCTAssertTrue(raw.equal(), @"format %@ scale %@: %zu differing pixels, first at (%zu, %zu)", format, scale,
                raw.differingPixels, raw.firstX, raw.firstY);
            XCTAssertEqual(general.compositeOmittedClips, 0u);
            XCTAssertEqual(general.compositeSplitEntries, 0u);
            // At scale 1 the rounded containers' interiors are below the split threshold.
            if (scale.doubleValue >= 2) {
                XCTAssertGreaterThan(specialized.compositeOmittedClips, 0u, @"scale %@", scale);
                XCTAssertGreaterThan(specialized.compositeSplitEntries, 0u, @"scale %@", scale);
            }
        }
    }
}

// Solid fills are a declared approximation of the 4x4 raster they replace (its storage rounding):
// within the display-space gate, with no atlas raster for them.
- (void)testSolidFillsMatchTheirRasterWithinTheDisplayGate {
    IPR_REQUIRE_METAL();
    for (NSNumber *scale in @[@1, @2, @3]) {
        IPRLayer *root = solidFillScene();
        ipr::FrameMetrics rastered;
        ipr::FrameMetrics direct;
        IPRTextureReadback *expected = [self render:root scale:scale.doubleValue format:MTLPixelFormatBGRA8Unorm
                                           variants:YES solidFills:NO metrics:&rastered];
        IPRTextureReadback *actual = [self render:root scale:scale.doubleValue format:MTLPixelFormatBGRA8Unorm
                                         variants:YES solidFills:YES metrics:&direct];
        const auto display = ipr::testing::compareDisplaySpace(actual.imageView, expected.imageView);
        XCTAssertTrue(display.withinGate(), @"scale %@: max %d levels, p99.9 %d", scale, display.worst().maxLevels,
            display.worst().p999Levels);
        XCTAssertEqual(rastered.solidFillEntries, 0u);
        XCTAssertGreaterThanOrEqual(direct.solidFillEntries, 5u, @"scale %@", scale);
    }
}

@end
