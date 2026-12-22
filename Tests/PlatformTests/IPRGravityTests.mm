//
//  Created by ktiays on 2026/9/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
@interface IPRGravityTests : XCTestCase
@end

@implementation IPRGravityTests

// Child 16x16 at (24,24) inside a 64x64 root, with quadrant content. Expected rect is the
// content's rect in root points; the quadrant colors confirm orientation and stretching.
- (void)_checkGravity:(IPRLayerContentGravity)gravity
          renderScale:(CGFloat)scale
            pixelSize:(CGSize)pixelSize
         expectedRect:(CGRect)expectedRect {
    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 64, 64);

    IPRLayer *child = [[IPRLayer alloc] init];
    child.frame = CGRectMake(24, 24, 16, 16);
    child.contentGravity = gravity;
    child.content = [[IPRQuadrantContent alloc] initWithPixelSize:pixelSize
                                                          topLeft:IPRRed
                                                         topRight:IPRGreen
                                                       bottomLeft:IPRBlue
                                                      bottomRight:IPRWhite];
    [root addSublayer:child];

    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:scale] render];

    // Sample just inside each corner of the expected rect (in pixels) and just outside.
    CGRect px = CGRectMake(expectedRect.origin.x * scale, expectedRect.origin.y * scale,
                           expectedRect.size.width * scale, expectedRect.size.height * scale);
    NSUInteger minX = (NSUInteger)lround(CGRectGetMinX(px));
    NSUInteger minY = (NSUInteger)lround(CGRectGetMinY(px));
    NSUInteger maxX = (NSUInteger)lround(CGRectGetMaxX(px)) - 1;
    NSUInteger maxY = (NSUInteger)lround(CGRectGetMaxY(px)) - 1;

    IPRAssertPixel(output, minX, minY, IPRRed, 0.02f);
    IPRAssertPixel(output, maxX, minY, IPRGreen, 0.02f);
    IPRAssertPixel(output, minX, maxY, IPRBlue, 0.02f);
    IPRAssertPixel(output, maxX, maxY, IPRWhite, 0.02f);
    if (minY > 0) IPRAssertPixel(output, minX, minY - 1, IPRClear, 0.02f);
    if (maxY + 1 < output.texture.height) IPRAssertPixel(output, maxX, maxY + 1, IPRClear, 0.02f);
    if (minX > 0) {
        IPRAssertPixel(output, minX - 1, minY, IPRClear, 0.02f);
    }
    if (maxX + 1 < output.texture.width) {
        IPRAssertPixel(output, maxX + 1, maxY, IPRClear, 0.02f);
    }
}

- (void)testResizeAtScale1And2 {
    IPR_REQUIRE_METAL();
    [self _checkGravity:IPRLayerContentGravityResize renderScale:1 pixelSize:CGSizeMake(32, 32) expectedRect:CGRectMake(24, 24, 16, 16)];
    [self _checkGravity:IPRLayerContentGravityResize renderScale:2 pixelSize:CGSizeMake(32, 32) expectedRect:CGRectMake(24, 24, 16, 16)];
}

- (void)testCenterUsesPointsAtEveryScale {
    IPR_REQUIRE_METAL();
    // 32 px content is 32 pt at 1x: centred in 16 pt bounds → (-8, -8, 32, 32) local.
    [self _checkGravity:IPRLayerContentGravityCenter renderScale:1 pixelSize:CGSizeMake(32, 32) expectedRect:CGRectMake(16, 16, 32, 32)];
    // 32 px content is 16 pt at 2x: fills the bounds exactly.
    [self _checkGravity:IPRLayerContentGravityCenter renderScale:2 pixelSize:CGSizeMake(32, 32) expectedRect:CGRectMake(24, 24, 16, 16)];
}

- (void)testCornersUsePoints {
    IPR_REQUIRE_METAL();
    [self _checkGravity:IPRLayerContentGravityTopLeft renderScale:1 pixelSize:CGSizeMake(32, 32) expectedRect:CGRectMake(24, 24, 32, 32)];
    [self _checkGravity:IPRLayerContentGravityBottomRight renderScale:1 pixelSize:CGSizeMake(32, 32) expectedRect:CGRectMake(8, 8, 32, 32)];
    [self _checkGravity:IPRLayerContentGravityTopLeft renderScale:2 pixelSize:CGSizeMake(32, 32) expectedRect:CGRectMake(24, 24, 16, 16)];
    [self _checkGravity:IPRLayerContentGravityBottomRight renderScale:2 pixelSize:CGSizeMake(32, 32) expectedRect:CGRectMake(24, 24, 16, 16)];
}

- (void)testResizeAspectAndFill {
    IPR_REQUIRE_METAL();
    // A 2:1 image in square bounds must letterbox for aspect-fit and overflow for aspect-fill.
    // At both scales, stretch (16x16), fit (16x8), and fill (32x16) are distinguishable.
    for (CGFloat scale : {1.0, 2.0}) {
        [self _checkGravity:IPRLayerContentGravityResize renderScale:scale pixelSize:CGSizeMake(64, 32)
              expectedRect:CGRectMake(24, 24, 16, 16)];
        [self _checkGravity:IPRLayerContentGravityResizeAspect renderScale:scale pixelSize:CGSizeMake(64, 32)
              expectedRect:CGRectMake(24, 28, 16, 8)];
        [self _checkGravity:IPRLayerContentGravityResizeAspectFill renderScale:scale pixelSize:CGSizeMake(64, 32)
              expectedRect:CGRectMake(16, 24, 32, 16)];
    }
}

// Content rect honours bounds.origin (content is laid out inside `bounds`, which is offset).
- (void)testBoundsOriginOffsetsContentAndSublayers {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 64, 64);

    IPRLayer *L = [[IPRLayer alloc] init];
    L.position = CGPointMake(32, 32);
    L.bounds = CGRectMake(10, 0, 32, 32);   // frame is (16,16,32,32); local origin lands at (6,16)
    L.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:IPRGreen];
    [root addSublayer:L];

    IPRLayer *child = [[IPRLayer alloc] init];
    child.frame = CGRectMake(10, 0, 8, 8);   // local (10,0) → root (16,16)
    child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(8, 8) color:IPRRed];
    [L addSublayer:child];

    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    // L's content covers bounds (10,0,32,32) local → root (16,16)-(48,48).
    IPRAssertPixel(output, 16, 24, IPRGreen, 0.02f);
    IPRAssertPixel(output, 47, 47, IPRGreen, 0.02f);
    IPRAssertPixel(output, 15, 24, IPRClear, 0.02f);
    // child at local (10,0) → root (16,16), drawn above L's content.
    IPRAssertPixel(output, 16, 16, IPRRed, 0.02f);
    IPRAssertPixel(output, 23, 23, IPRRed, 0.02f);
    IPRAssertPixel(output, 24, 16, IPRGreen, 0.02f);
}

// Edge antialiasing (`allowsEdgeAntialiasing`): a contents
// rectangle whose edges fall inside pixels widens to the pixels it touches, and each boundary
// pixel takes the fraction it covers; without it an edge covers the pixels whose centers it covers.
- (void)testEdgeAntialiasingCoversBoundaryPixelsByArea {
    IPR_REQUIRE_METAL();
    for (BOOL allows : {NO, YES}) {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 20, 20);
        IPRLayer *layer = [IPRLayer new];
        // At scale 2 the content spans pixels 4.6 .. 14.8 horizontally and 6.6 .. 13.0 vertically.
        layer.frame = CGRectMake(2.3, 3.3, 5.1, 3.2);
        layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(8, 8) color:IPRRed];
        layer.allowsEdgeAntialiasing = allows;
        XCTAssertEqual(layer.edgeAntialiasingMask, 15u);
        [root addSublayer:layer];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:2] render];
        auto red = [](float alpha) { return simd_make_float4(alpha, 0, 0, alpha); };
        if (allows) {
            IPRAssertPixel(out, 4, 9, red(0.4f), 0.02f);
            IPRAssertPixel(out, 14, 9, red(0.8f), 0.02f);
            IPRAssertPixel(out, 9, 6, red(0.4f), 0.02f);
            IPRAssertPixel(out, 4, 6, red(0.16f), 0.02f);
            IPRAssertPixel(out, 9, 9, red(1), 0.02f);
            IPRAssertPixel(out, 9, 13, IPRClear, 0.02f);
            IPRAssertPixel(out, 15, 9, IPRClear, 0.02f);
        } else {
            IPRAssertPixel(out, 4, 9, IPRClear, 0.02f);
            IPRAssertPixel(out, 5, 9, red(1), 0.02f);
            IPRAssertPixel(out, 14, 9, red(1), 0.02f);
            IPRAssertPixel(out, 9, 6, IPRClear, 0.02f);
            IPRAssertPixel(out, 9, 7, red(1), 0.02f);
        }
    }
    // A mask without the left edge leaves that edge on its pixel centers.
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 20, 20);
    IPRLayer *layer = [IPRLayer new];
    layer.frame = CGRectMake(2.3, 3.3, 5.1, 3.2);
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(8, 8) color:IPRRed];
    layer.allowsEdgeAntialiasing = YES;
    layer.edgeAntialiasingMask = 2 | 4 | 8;
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:2] render];
    IPRAssertPixel(out, 4, 9, IPRClear, 0.02f);
    IPRAssertPixel(out, 14, 9, simd_make_float4(0.8f, 0, 0, 0.8f), 0.02f);
}

@end
