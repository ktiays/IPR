//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <algorithm>
#include <cmath>
#include <vector>

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRColorMatrixFilter.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRSDFLayer.h"

/// IPRColorMatrixFilter: straight-value semantics, the unclamped straight result, the constant
/// column on transparent texels, pass-through, invalidation, rejected inputs, chains, backdrops,
/// and region-wise matrix evaluations.
@interface IPRColorMatrixTests : XCTestCase
@end

@implementation IPRColorMatrixTests

static IPRLayer *IPRColorMatrixSolidLayer(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

static IPRColorMatrixFilter *IPRColorMatrixFilterWithMatrix(IPRColorMatrix matrix) {
    IPRColorMatrixFilter *filter = [IPRColorMatrixFilter new];
    filter.colorMatrix = matrix;
    return filter;
}

static IPRColorMatrix IPRSwapRedGreen(void) {
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = 0;
    matrix.m12 = 1;
    matrix.m21 = 1;
    matrix.m22 = 0;
    return matrix;
}

static const simd_float4 IPRHalfRed = { 0.5f, 0, 0, 0.5f };   // premultiplied (1, 0, 0, 0.5)

// MARK: - Semantics

// The identity matrix leaves every pixel untouched, inside and outside the layer.
- (void)testIdentityPassesThrough {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRColorMatrixSolidLayer(CGRectMake(24, 24, 16, 16), IPRHalfRed);
    layer.filters = @[ IPRColorMatrixFilterWithMatrix(IPRColorMatrixIdentity) ];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRHalfRed, .01f);
    IPRAssertPixel(out, 24, 24, IPRHalfRed, .01f);
    IPRAssertPixel(out, 39, 39, IPRHalfRed, .01f);
    IPRAssertPixel(out, 23, 32, IPRClear, .01f);
    IPRAssertPixel(out, 40, 32, IPRClear, .01f);
}

// The matrix reads straight values and the result is premultiplied by the new alpha: a constant
// green of 0.5 on half-transparent red stores a quarter of green.
- (void)testMatrixReadsStraightValuesAndPremultipliesResult {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *half = IPRColorMatrixSolidLayer(CGRectMake(0, 0, 32, 64), IPRHalfRed);
    IPRLayer *opaque = IPRColorMatrixSolidLayer(CGRectMake(32, 0, 32, 64), simd_make_float4(0.5f, 0.5f, 0.5f, 1));
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m25 = 0.5f;
    half.filters = @[ IPRColorMatrixFilterWithMatrix(matrix) ];
    opaque.filters = @[ IPRColorMatrixFilterWithMatrix(matrix) ];
    [root addSublayer:half];
    [root addSublayer:opaque];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 32, simd_make_float4(0.5f, 0.25f, 0, 0.5f), .01f);
    IPRAssertPixel(out, 48, 32, simd_make_float4(0.5f, 1, 0.5f, 1), .01f);

    // Scaling alpha scales the stored color with it.
    matrix = IPRColorMatrixIdentity;
    matrix.m44 = 0.5f;
    half.filters = @[ IPRColorMatrixFilterWithMatrix(matrix) ];
    opaque.filters = @[ IPRColorMatrixFilterWithMatrix(matrix) ];
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 32, simd_make_float4(0.25f, 0, 0, 0.25f), .01f);
    IPRAssertPixel(out, 48, 32, simd_make_float4(0.25f, 0.25f, 0.25f, 0.5f), .01f);
}

// The straight color is not clamped before premultiplication: red plus alpha on half-transparent
// red stores 0.75 red at 0.5 alpha. The new alpha is: a constant alpha of 1 leaves opaque texels
// as they are instead of doubling their color. The stored result is bounded to [0, 1].
- (void)testStraightColorIsNotClampedButAlphaIs {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *half = IPRColorMatrixSolidLayer(CGRectMake(0, 0, 32, 64), IPRHalfRed);
    IPRLayer *full = IPRColorMatrixSolidLayer(CGRectMake(32, 0, 32, 64), simd_make_float4(0.6f, 0.2f, 0.3f, 1));
    IPRColorMatrix redPlusAlpha = IPRColorMatrixIdentity;
    redPlusAlpha.m14 = 1;
    IPRColorMatrix redTwice = IPRColorMatrixIdentity;
    redTwice.m11 = 2;
    half.filters = @[ IPRColorMatrixFilterWithMatrix(redPlusAlpha) ];
    full.filters = @[ IPRColorMatrixFilterWithMatrix(redTwice) ];
    [root addSublayer:half];
    [root addSublayer:full];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 32, simd_make_float4(0.75f, 0, 0, 0.5f), .01f);
    IPRAssertPixel(out, 48, 32, simd_make_float4(1, 0.2f, 0.3f, 1), .01f);

    IPRColorMatrix opaque = IPRColorMatrixIdentity;
    opaque.m45 = 1;
    IPRColorMatrix negativeAlpha = IPRColorMatrixIdentity;
    negativeAlpha.m45 = -0.75f;
    half.filters = @[ IPRColorMatrixFilterWithMatrix(opaque) ];
    full.filters = @[ IPRColorMatrixFilterWithMatrix(negativeAlpha) ];
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 32, IPRRed, .01f);
    IPRAssertPixel(out, 48, 32, simd_make_float4(0.15f, 0.05f, 0.075f, 0.25f), .01f);
}

// A constant alpha reaches the transparent texels of the layer's domain (a clear quadrant of the
// content) and nothing beyond it (the empty bounds around a small child).
- (void)testConstantAlphaReachesTransparentTexels {
    IPR_REQUIRE_METAL();
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m45 = 0.5f;

    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = [IPRLayer new];
    layer.frame = CGRectMake(16, 16, 32, 32);
    layer.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(32, 32) topLeft:IPRClear topRight:IPRRed bottomLeft:IPRHalfRed bottomRight:IPRRed];
    layer.filters = @[ IPRColorMatrixFilterWithMatrix(matrix) ];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 24, 24, simd_make_float4(0, 0, 0, 0.5f), .01f);         // clear texel, tinted
    IPRAssertPixel(out, 40, 24, IPRRed, .01f);                                 // opaque stays opaque
    IPRAssertPixel(out, 24, 40, IPRRed, .01f);                                 // (1, 0, 0, 0.5) becomes opaque red
    IPRAssertPixel(out, 8, 8, IPRClear, .01f);                                 // outside the raster
    IPRAssertPixel(out, 56, 56, IPRClear, .01f);

    IPRLayer *root2 = [IPRLayer new];
    root2.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *parent = [IPRLayer new];
    parent.frame = CGRectMake(16, 16, 32, 32);
    parent.filters = @[ IPRColorMatrixFilterWithMatrix(matrix) ];
    [parent addSublayer:IPRColorMatrixSolidLayer(CGRectMake(12, 12, 8, 8), IPRGreen)];
    [root2 addSublayer:parent];
    out = [[IPRTestHarness harnessWithLayer:root2 renderScale:1] render];
    // The matrix keeps its input's domain, so the parent's empty bounds stay clear.
    IPRAssertPixel(out, 32, 32, IPRGreen, .01f);
    IPRAssertPixel(out, 18, 18, IPRClear, .01f);
    IPRAssertPixel(out, 45, 45, IPRClear, .01f);
    IPRAssertPixel(out, 14, 14, IPRClear, .01f);
    IPRAssertPixel(out, 49, 49, IPRClear, .01f);
}

// A zero alpha row stores nothing; an inverted alpha makes clear texels opaque black and opaque
// texels clear.
- (void)testAlphaRowRewritesCoverage {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = [IPRLayer new];
    layer.frame = CGRectMake(16, 16, 32, 32);
    layer.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(32, 32) topLeft:IPRClear topRight:IPRRed bottomLeft:IPRHalfRed bottomRight:IPRWhite];
    IPRColorMatrix zero = IPRColorMatrixIdentity;
    zero.m44 = 0;
    layer.filters = @[ IPRColorMatrixFilterWithMatrix(zero) ];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    for (NSUInteger x : {24u, 40u}) {
        for (NSUInteger y : {24u, 40u}) {
            IPRAssertPixel(out, x, y, IPRClear, .01f);
        }
    }

    IPRColorMatrix invert = IPRColorMatrixIdentity;
    invert.m44 = -1;
    invert.m45 = 1;
    layer.filters = @[ IPRColorMatrixFilterWithMatrix(invert) ];
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 24, 24, simd_make_float4(0, 0, 0, 1), .01f);
    IPRAssertPixel(out, 40, 24, IPRClear, .01f);
    IPRAssertPixel(out, 24, 40, IPRHalfRed, .01f);
    IPRAssertPixel(out, 40, 40, IPRClear, .01f);
}

// MARK: - Model

// A non-finite entry is ignored and the previous matrix kept.
- (void)testNonFiniteMatrixIsIgnored {
    IPRColorMatrixFilter *filter = [IPRColorMatrixFilter new];
    XCTAssertTrue(IPRColorMatrixEqualToMatrix(filter.colorMatrix, IPRColorMatrixIdentity));
    IPRColorMatrix swap = IPRSwapRedGreen();
    filter.colorMatrix = swap;
    XCTAssertTrue(IPRColorMatrixEqualToMatrix(filter.colorMatrix, swap));
    IPRColorMatrix invalid = swap;
    invalid.m35 = NAN;
    filter.colorMatrix = invalid;
    XCTAssertTrue(IPRColorMatrixEqualToMatrix(filter.colorMatrix, swap));
    invalid.m35 = INFINITY;
    filter.colorMatrix = invalid;
    XCTAssertTrue(IPRColorMatrixEqualToMatrix(filter.colorMatrix, swap));
}

// A matrix change requests a frame and changes the output; an unchanged matrix does not.
- (void)testMatrixChangeRequestsFrame {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRColorMatrixSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
    IPRColorMatrixFilter *filter = IPRColorMatrixFilterWithMatrix(IPRColorMatrixIdentity);
    layer.filters = @[ filter ];
    [root addSublayer:layer];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    IPRAssertPixel(out, 32, 32, IPRRed, .01f);
    NSUInteger frames = out.frameCount;
    filter.colorMatrix = IPRColorMatrixIdentity;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames, @"no change, no frame");
    filter.colorMatrix = IPRSwapRedGreen();
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 1);
    IPRAssertPixel(out, 32, 32, IPRGreen, .01f);
}

// A field is not color: the layer is not drawn.
- (void)testFieldInputIsRejected {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRSDFLayer *sdf = [IPRSDFLayer new];
    sdf.frame = CGRectMake(8, 8, 48, 48);
    [root addSublayer:sdf];
    sdf.effect = [IPRSDFOutputEffect new];
    [sdf addSublayer:IPRMakeSDFElement(CGRectMake(8, 8, 32, 32), 4, IPRCornerCurveCircular)];
    sdf.filters = @[ IPRColorMatrixFilterWithMatrix(IPRSwapRedGreen()) ];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRClear, .01f);
}

// MARK: - Chains and backdrops

// After a blur the matrix maps the blurred raster, halo included.
- (void)testAppliesAfterBlur {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRColorMatrixSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 2;
    layer.filters = @[ blur, IPRColorMatrixFilterWithMatrix(IPRSwapRedGreen()) ];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    simd_float4 centre = [out pixelAtX:32 y:32];
    XCTAssertGreaterThan(centre.w, 0.95f);
    XCTAssertEqualWithAccuracy(centre.y, centre.w, .02f);
    XCTAssertLessThan(centre.x + centre.z, .02f);
    simd_float4 halo = [out pixelAtX:22 y:32];
    XCTAssertGreaterThan(halo.w, 0.05f);
    XCTAssertLessThan(halo.w, 0.5f);
    XCTAssertEqualWithAccuracy(halo.y, halo.w, .02f);
    XCTAssertLessThan(halo.x + halo.z, .02f);
}

// On a backdrop layer the matrix maps the capture beneath the window.
- (void)testBackdropCaptureIsMapped {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRColorMatrixSolidLayer(CGRectMake(0, 0, 64, 64), IPRGreen)];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(24, 24, 16, 16);
    backdrop.filters = @[ IPRColorMatrixFilterWithMatrix(IPRSwapRedGreen()) ];
    [root addSublayer:backdrop];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRRed, .01f);
    IPRAssertPixel(out, 24, 24, IPRRed, .01f);
    IPRAssertPixel(out, 39, 39, IPRRed, .01f);
    IPRAssertPixel(out, 23, 32, IPRGreen, .01f);
    IPRAssertPixel(out, 40, 32, IPRGreen, .01f);
}

// MARK: - Matrix evaluation cases

static simd_float4 IPRExpectedColorMatrix(simd_float4 premultiplied, IPRColorMatrix m) {
    const float a = premultiplied.w;
    const simd_float3 straight = a > 0.0f ? premultiplied.xyz / a : simd_make_float3(0, 0, 0);
    const simd_float4 src = simd_make_float4(straight, a);
    const simd_float4 mapped = simd_make_float4(
        m.m11 * src.x + m.m12 * src.y + m.m13 * src.z + m.m14 * src.w + m.m15,
        m.m21 * src.x + m.m22 * src.y + m.m23 * src.z + m.m24 * src.w + m.m25,
        m.m31 * src.x + m.m32 * src.y + m.m33 * src.z + m.m34 * src.w + m.m35,
        m.m41 * src.x + m.m42 * src.y + m.m43 * src.z + m.m44 * src.w + m.m45
    );
    const float outAlpha = std::clamp(mapped.w, 0.0f, 1.0f);
    return simd_make_float4(simd_clamp(mapped.xyz * outAlpha, 0.0f, 1.0f), outAlpha);
}

// Analytic evaluation for colorMatrix across six 16 x 16 RGBA test regions:
// (1, 0, 0, 1), (1, 0, 0, 0.5), (0.5, 0.5, 0.5, 1), (0.6, 0.2, 0.3, 1), clear, and (0.2, 0.4, 0.8, 0.25).
- (void)testColorMatrixReferenceCases {
    IPR_REQUIRE_METAL();
    static const float regions[6][4] = {
        {1, 0, 0, 1}, {1, 0, 0, 0.5f}, {0.5f, 0.5f, 0.5f, 1}, {0.6f, 0.2f, 0.3f, 1}, {0, 0, 0, 0}, {0.2f, 0.4f, 0.8f, 0.25f},
    };
    simd_float4 quantizedRegions[6];
    for (size_t i = 0; i < 6; ++i) {
        const float *c = regions[i];
        quantizedRegions[i] = simd_make_float4(
            lroundf(c[0] * c[3] * 255) / 255.0f,
            lroundf(c[1] * c[3] * 255) / 255.0f,
            lroundf(c[2] * c[3] * 255) / 255.0f,
            lroundf(c[3] * 255) / 255.0f
        );
    }
    const size_t width = 96, height = 16;
    std::vector<uint8_t> pixels(width * height * 4);
    for (size_t y = 0; y < height; ++y) {
        for (size_t x = 0; x < width; ++x) {
            const float *c = regions[x / 16];
            uint8_t *p = pixels.data() + (y * width + x) * 4;
            p[0] = (uint8_t)lroundf(c[0] * c[3] * 255);
            p[1] = (uint8_t)lroundf(c[1] * c[3] * 255);
            p[2] = (uint8_t)lroundf(c[2] * c[3] * 255);
            p[3] = (uint8_t)lroundf(c[3] * 255);
        }
    }
    CGColorSpaceRef colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef bitmap = CGBitmapContextCreate(pixels.data(), width, height, 8, width * 4, colorSpace, kCGImageAlphaPremultipliedLast);
    CGImageRef image = CGBitmapContextCreateImage(bitmap);
    CGContextRelease(bitmap);
    CGColorSpaceRelease(colorSpace);

    typedef struct {
        const char *name;
        IPRColorMatrix matrix;
    } IPRColorMatrixCase;
    IPRColorMatrix identity = IPRColorMatrixIdentity;
    IPRColorMatrix greenBias = identity;
    greenBias.m25 = 0.5f;
    IPRColorMatrix alphaZero = identity;
    alphaZero.m44 = 0;
    IPRColorMatrix redTwice = identity;
    redTwice.m11 = 2;
    IPRColorMatrix alphaBias = identity;
    alphaBias.m45 = 0.5f;
    IPRColorMatrix half = identity;
    half.m11 = half.m22 = half.m33 = 0.5f;
    IPRColorMatrix invertAlpha = identity;
    invertAlpha.m44 = -1;
    invertAlpha.m45 = 1;
    IPRColorMatrix redPlusAlpha = identity;
    redPlusAlpha.m14 = 1;
    IPRColorMatrix alphaHalf = identity;
    alphaHalf.m44 = 0.5f;
    IPRColorMatrix negativeRed = identity;
    negativeRed.m11 = -1;
    negativeRed.m15 = 0.25f;
    IPRColorMatrix swap = IPRSwapRedGreen();
    IPRColorMatrix alphaFromRed = identity;
    alphaFromRed.m41 = 1;
    alphaFromRed.m44 = 0;
    IPRColorMatrix greenBiasAlphaHalf = greenBias;
    greenBiasAlphaHalf.m44 = 0.5f;
    IPRColorMatrix redBiasAlphaHalf = identity;
    redBiasAlphaHalf.m15 = 0.25f;
    redBiasAlphaHalf.m44 = 0.5f;
    IPRColorMatrix alphaMinus = identity;
    alphaMinus.m45 = -0.75f;
    IPRColorMatrix alphaFromRedTwice = identity;
    alphaFromRedTwice.m41 = 2;
    alphaFromRedTwice.m44 = 0;
    IPRColorMatrix alphaScaled = identity;
    alphaScaled.m44 = 8;
    alphaScaled.m45 = -1;
    const IPRColorMatrixCase cases[] = {
        {"identity", identity},
        {"green bias 0.5", greenBias},
        {"alpha row zero", alphaZero},
        {"red x2", redTwice},
        {"alpha bias 0.5", alphaBias},
        {"rgb x0.5", half},
        {"invert alpha", invertAlpha},
        {"red += alpha", redPlusAlpha},
        {"alpha x0.5", alphaHalf},
        {"red = 0.25 - red", negativeRed},
        {"swap R,G", swap},
        {"alpha = red", alphaFromRed},
        {"green bias 0.5 + alpha x0.5", greenBiasAlphaHalf},
        {"red bias 0.25 + alpha x0.5", redBiasAlphaHalf},
        {"alpha - 0.75", alphaMinus},
        {"alpha = 2 red", alphaFromRedTwice},
        {"alpha x8 - 1", alphaScaled},
    };
    for (const IPRColorMatrixCase &testCase : cases) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, width, height);
        IPRLayer *layer = [IPRLayer new];
        layer.frame = root.frame;
        layer.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        layer.filters = @[ IPRColorMatrixFilterWithMatrix(testCase.matrix) ];
        [root addSublayer:layer];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        for (size_t region = 0; region < 6; ++region) {
            simd_float4 actual = [out pixelAtX:region * 16 + 8 y:8];
            simd_float4 expected = IPRExpectedColorMatrix(quantizedRegions[region], testCase.matrix);
            XCTAssertTrue(IPRPixelEquals(actual, expected, 2.5f / 255.f),
                @"%s, region %zu: (%.4f, %.4f, %.4f, %.4f), expected (%.4f, %.4f, %.4f, %.4f)", testCase.name, region,
                actual.x, actual.y, actual.z, actual.w, expected.x, expected.y, expected.z, expected.w);
        }
    }

    // Alpha saturates to 0 even for diagonal matrices with negative m44, so nothing is stored.
    IPRColorMatrix negateRedAlpha = identity;
    negateRedAlpha.m11 = -1;
    negateRedAlpha.m44 = -1;
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, width, height);
    IPRLayer *layer = [IPRLayer new];
    layer.frame = root.frame;
    layer.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    layer.filters = @[ IPRColorMatrixFilterWithMatrix(negateRedAlpha) ];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    for (size_t region = 0; region < 6; ++region) {
        IPRAssertPixel(out, region * 16 + 8, 8, IPRClear, .01f);
    }
    CGImageRelease(image);
}

@end
