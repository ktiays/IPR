//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <algorithm>
#include <cmath>
#include <vector>

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRColorMatrixFilter.h"
#import "include/IPRMultiplyColorFilter.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRSDFLayer.h"

/// IPRMultiplyColorFilter: the premultiplied product, pass-through, invalidation, rejected
/// inputs, backdrops, and region-wise evaluation.
@interface IPRMultiplyColorTests : XCTestCase
@end

@implementation IPRMultiplyColorTests

static IPRLayer *IPRMultiplySolidLayer(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

static IPRMultiplyColorFilter *IPRMultiplyFilter(IPRColor color) {
    IPRMultiplyColorFilter *filter = [IPRMultiplyColorFilter new];
    filter.color = color;
    return filter;
}

// The texel's premultiplied channels are multiplied by the color premultiplied by its alpha.
- (void)testMultipliesPremultipliedChannels {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *half = IPRMultiplySolidLayer(CGRectMake(0, 0, 32, 32), simd_make_float4(0.5f, 0, 0, 0.5f));
    IPRLayer *grey = IPRMultiplySolidLayer(CGRectMake(32, 0, 32, 32), simd_make_float4(0.5f, 0.5f, 0.5f, 1));
    IPRLayer *tint = IPRMultiplySolidLayer(CGRectMake(0, 32, 32, 32), simd_make_float4(0.05f, 0.1f, 0.2f, 0.25f));
    for (IPRLayer *layer in @[ half, grey, tint ]) {
        layer.filters = @[ IPRMultiplyFilter(IPRColorMake(0.5f, 1, 0.25f, 1)) ];
        [root addSublayer:layer];
    }
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(0.25f, 0, 0, 0.5f), .01f);
    IPRAssertPixel(out, 48, 16, simd_make_float4(0.25f, 0.5f, 0.125f, 1), .01f);
    IPRAssertPixel(out, 16, 48, simd_make_float4(0.025f, 0.1f, 0.05f, 0.25f), .01f);

    // The color's alpha scales the texel's alpha and, through premultiplication, its color.
    for (IPRLayer *layer in @[ half, grey, tint ]) {
        layer.filters = @[ IPRMultiplyFilter(IPRColorMake(0.5f, 0.5f, 0.5f, 0.5f)) ];
    }
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(0.125f, 0, 0, 0.25f), .01f);
    IPRAssertPixel(out, 48, 16, simd_make_float4(0.125f, 0.125f, 0.125f, 0.5f), .01f);
    IPRAssertPixel(out, 16, 48, simd_make_float4(0.0125f, 0.025f, 0.05f, 0.125f), .01f);
}

// Opaque white passes the input through; opaque black keeps only the alpha; a transparent color
// erases everything.
- (void)testWhiteBlackAndTransparent {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRMultiplySolidLayer(CGRectMake(24, 24, 16, 16), simd_make_float4(0.5f, 0, 0, 0.5f));
    layer.filters = @[ [IPRMultiplyColorFilter new] ];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, simd_make_float4(0.5f, 0, 0, 0.5f), .01f);
    IPRAssertPixel(out, 23, 32, IPRClear, .01f);
    layer.filters = @[ IPRMultiplyFilter(IPRColorMake(0, 0, 0, 1)) ];
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, simd_make_float4(0, 0, 0, 0.5f), .01f);
    layer.filters = @[ IPRMultiplyFilter(IPRColorMake(1, 1, 1, 0)) ];
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRClear, .01f);
}

// Components clamp to [0, 1]; non-finite colors are ignored; a change requests a frame.
- (void)testModelAndInvalidation {
    IPR_REQUIRE_METAL();
    IPRMultiplyColorFilter *filter = [IPRMultiplyColorFilter new];
    XCTAssertTrue(IPRColorEqualToColor(filter.color, IPRColorMake(1, 1, 1, 1)));
    filter.color = IPRColorMake(-0.5f, 2, 1, 1);
    XCTAssertTrue(IPRColorEqualToColor(filter.color, IPRColorMake(0, 1, 1, 1)));
    filter.color = IPRColorMake(NAN, 1, 1, 1);
    XCTAssertTrue(IPRColorEqualToColor(filter.color, IPRColorMake(0, 1, 1, 1)));

    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRMultiplySolidLayer(CGRectMake(24, 24, 16, 16), IPRWhite);
    layer.filters = @[ filter ];
    [root addSublayer:layer];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    IPRAssertPixel(out, 32, 32, simd_make_float4(0, 1, 1, 1), .01f);
    NSUInteger frames = out.frameCount;
    filter.color = IPRColorMake(0, 1, 1, 1);
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames, @"no change, no frame");
    filter.color = IPRColorMake(1, 0, 0, 1);
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 1);
    IPRAssertPixel(out, 32, 32, IPRRed, .01f);
}

// A field is not color: the layer is not drawn.
- (void)testFieldInputTakesTheFold {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRSDFLayer *sdf = [IPRSDFLayer new];
    sdf.frame = CGRectMake(8, 8, 48, 48);
    [root addSublayer:sdf];
    sdf.effect = [IPRSDFOutputEffect new];
    [sdf addSublayer:IPRMakeSDFElement(CGRectMake(8, 8, 32, 32), 4, IPRCornerCurveCircular)];
    IPRTestOutput *plain = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    const simd_float4 field = [plain pixelAtX:32 y:32];
    // A first `multiplyColor` builds no filter node: it folds into the layer's draw color, which a field's data does not take, as it takes no opacity.
    sdf.filters = @[ IPRMultiplyFilter(IPRColorMake(1, 0, 0, 1)) ];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, field, .01f);
    // After another node it is a matrix node, whose input must be color: the layer is not drawn.
    IPRColorMatrixFilter *swap = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = 0;
    matrix.m12 = 1;
    swap.colorMatrix = matrix;
    sdf.filters = @[ swap, IPRMultiplyFilter(IPRColorMake(1, 0, 0, 1)) ];
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRClear, .01f);
}

// On a backdrop layer the product maps the capture beneath the window.
- (void)testBackdropCaptureIsMapped {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRMultiplySolidLayer(CGRectMake(0, 0, 64, 64), IPRWhite)];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(24, 24, 16, 16);
    backdrop.filters = @[ IPRMultiplyFilter(IPRColorMake(1, 0.5f, 0, 1)) ];
    [root addSublayer:backdrop];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, simd_make_float4(1, 0.5f, 0, 1), .01f);
    IPRAssertPixel(out, 23, 32, IPRWhite, .01f);
}

// Analytic premultiplied multiplyColor output across six 16 x 16 RGBA test regions:
// (1, 0, 0, 1), (1, 0, 0, 0.5), (0.5, 0.5, 0.5, 1), (0.6, 0.2, 0.3, 1), clear, and (0.2, 0.4, 0.8, 0.25).
- (void)testMultiplyColorRegions {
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
        IPRColor color;
    } IPRMultiplyCase;
    const IPRMultiplyCase cases[] = {
        {"(0.5, 1, 0.25, 1)", IPRColorMake(0.5f, 1, 0.25f, 1)},
        {"(1, 1, 1, 0.5)", IPRColorMake(1, 1, 1, 0.5f)},
        {"(0.5, 0.5, 0.5, 0.5)", IPRColorMake(0.5f, 0.5f, 0.5f, 0.5f)},
        {"(0, 0, 0, 1)", IPRColorMake(0, 0, 0, 1)},
        {"(0, 0, 0, 0)", IPRColorMake(0, 0, 0, 0)},
        {"(1, 1, 1, 1)", IPRColorMake(1, 1, 1, 1)},
        {"(-0.5, 2, 1, 1) clamped to (0, 1, 1, 1)", IPRColorMake(-0.5f, 2, 1, 1)},
    };
    for (const IPRMultiplyCase &testCase : cases) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, width, height);
        IPRLayer *layer = [IPRLayer new];
        layer.frame = root.frame;
        layer.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        layer.filters = @[ IPRMultiplyFilter(testCase.color) ];
        [root addSublayer:layer];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        const float ca = std::clamp(testCase.color.alpha, 0.0f, 1.0f);
        const simd_float4 factor = simd_make_float4(
            std::clamp(testCase.color.red, 0.0f, 1.0f) * ca,
            std::clamp(testCase.color.green, 0.0f, 1.0f) * ca,
            std::clamp(testCase.color.blue, 0.0f, 1.0f) * ca,
            ca
        );
        for (size_t region = 0; region < 6; ++region) {
            simd_float4 actual = [out pixelAtX:region * 16 + 8 y:8];
            simd_float4 expected = quantizedRegions[region] * factor;
            XCTAssertTrue(IPRPixelEquals(actual, expected, 2.5f / 255.f),
                @"%s, region %zu: (%.4f, %.4f, %.4f, %.4f), expected (%.4f, %.4f, %.4f, %.4f)", testCase.name, region,
                actual.x, actual.y, actual.z, actual.w, expected.x, expected.y, expected.z, expected.w);
        }
    }
    CGImageRelease(image);
}

@end
