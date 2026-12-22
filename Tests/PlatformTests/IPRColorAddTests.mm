//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <algorithm>
#include <cmath>
#include <vector>

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRColorAddFilter.h"
#import "include/IPRColorBrightnessFilter.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRSDFLayer.h"

/// IPRColorAddFilter and IPRColorBrightnessFilter: the premultiplied add scaled by input alpha,
/// saturation, pass-through, invalidation, rejected inputs, backdrops, and region-wise evaluation
/// of `colorAdd` and `colorBrightness` filters.
@interface IPRColorAddTests : XCTestCase
@end

@implementation IPRColorAddTests

static IPRLayer *IPRColorAddSolidLayer(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

static IPRColorAddFilter *IPRColorAddFilterWithColor(IPRColor color) {
    IPRColorAddFilter *filter = [IPRColorAddFilter new];
    filter.color = color;
    return filter;
}

static IPRColorBrightnessFilter *IPRBrightnessFilterWithAmount(CGFloat amount) {
    IPRColorBrightnessFilter *filter = [IPRColorBrightnessFilter new];
    filter.amount = amount;
    return filter;
}

static const simd_float4 IPRHalfRed = { 0.5f, 0, 0, 0.5f };   // premultiplied (1, 0, 0, 0.5)

// MARK: - Semantics

// The color, premultiplied by its alpha, is scaled by the texel's alpha and added; the alpha is
// unchanged and a transparent texel stays transparent.
- (void)testColorAddScalesByInputAlpha {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *half = IPRColorAddSolidLayer(CGRectMake(0, 0, 32, 32), IPRHalfRed);
    IPRLayer *grey = IPRColorAddSolidLayer(CGRectMake(32, 0, 32, 32), simd_make_float4(0.5f, 0.5f, 0.5f, 1));
    IPRLayer *layer = [IPRLayer new];
    layer.frame = CGRectMake(0, 32, 64, 32);
    layer.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(64, 32) topLeft:IPRClear topRight:IPRHalfRed bottomLeft:IPRClear bottomRight:IPRRed];
    IPRColor add = IPRColorMake(0.25f, 0.5f, 0, 1);
    half.filters = @[ IPRColorAddFilterWithColor(add) ];
    grey.filters = @[ IPRColorAddFilterWithColor(add) ];
    layer.filters = @[ IPRColorAddFilterWithColor(add) ];
    [root addSublayer:half];
    [root addSublayer:grey];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(0.625f, 0.25f, 0, 0.5f), .01f);
    IPRAssertPixel(out, 48, 16, simd_make_float4(0.75f, 1, 0.5f, 1), .01f);
    IPRAssertPixel(out, 16, 40, IPRClear, .01f);                                   // transparent texels are untouched
    IPRAssertPixel(out, 48, 40, simd_make_float4(0.625f, 0.25f, 0, 0.5f), .01f);
    IPRAssertPixel(out, 48, 56, simd_make_float4(1, 0.5f, 0, 1), .01f);

    // A half-transparent color adds half as much; a transparent color adds nothing.
    half.filters = @[ IPRColorAddFilterWithColor(IPRColorMake(0.5f, 0, 0, 0.5f)) ];
    grey.filters = @[ IPRColorAddFilterWithColor(IPRColorMake(0, 0, 0.5f, 0)) ];
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(0.625f, 0, 0, 0.5f), .01f);
    IPRAssertPixel(out, 48, 16, simd_make_float4(0.5f, 0.5f, 0.5f, 1), .01f);
}

// The sum saturates at the storage limit: adding white to half-transparent red stores red at 1
// above its alpha of 0.5, and the other channels at the alpha.
- (void)testColorAddSaturatesAboveAlpha {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 32, 32);
    IPRLayer *half = IPRColorAddSolidLayer(root.frame, IPRHalfRed);
    half.filters = @[ IPRColorAddFilterWithColor(IPRColorMake(1, 1, 1, 1)) ];
    [root addSublayer:half];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(1, 0.5f, 0.5f, 0.5f), .01f);
}

// Brightness adds its amount to each channel per unit of alpha; a negative amount stops at zero,
// a large amount saturates.
- (void)testBrightnessAddsPerChannel {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *half = IPRColorAddSolidLayer(CGRectMake(0, 0, 32, 32), IPRHalfRed);
    IPRLayer *grey = IPRColorAddSolidLayer(CGRectMake(32, 0, 32, 32), simd_make_float4(0.5f, 0.5f, 0.5f, 1));
    IPRLayer *tint = IPRColorAddSolidLayer(CGRectMake(0, 32, 32, 32), simd_make_float4(0.05f, 0.1f, 0.2f, 0.25f));
    IPRLayer *red = IPRColorAddSolidLayer(CGRectMake(32, 32, 32, 32), IPRRed);
    for (IPRLayer *layer in @[ half, grey, tint, red ]) {
        layer.filters = @[ IPRBrightnessFilterWithAmount(0.25) ];
        [root addSublayer:layer];
    }
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(0.625f, 0.125f, 0.125f, 0.5f), .01f);
    IPRAssertPixel(out, 48, 16, simd_make_float4(0.75f, 0.75f, 0.75f, 1), .01f);
    IPRAssertPixel(out, 16, 48, simd_make_float4(0.1125f, 0.1625f, 0.2625f, 0.25f), .01f);
    IPRAssertPixel(out, 48, 48, simd_make_float4(1, 0.25f, 0.25f, 1), .01f);

    for (IPRLayer *layer in @[ half, grey, tint, red ]) {
        layer.filters = @[ IPRBrightnessFilterWithAmount(-0.25) ];
    }
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(0.375f, 0, 0, 0.5f), .01f);
    IPRAssertPixel(out, 48, 16, simd_make_float4(0.25f, 0.25f, 0.25f, 1), .01f);
    IPRAssertPixel(out, 16, 48, simd_make_float4(0, 0.0375f, 0.1375f, 0.25f), .01f);
    IPRAssertPixel(out, 48, 48, simd_make_float4(0.75f, 0, 0, 1), .01f);

    half.filters = @[ IPRBrightnessFilterWithAmount(2) ];
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(1, 1, 1, 0.5f), .01f);
}

// MARK: - Model

// A zero premultiplied add passes the input through, and the default values are such adds.
- (void)testZeroAddPassesThrough {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRColorAddSolidLayer(CGRectMake(24, 24, 16, 16), IPRHalfRed);
    layer.filters = @[ [IPRColorAddFilter new], [IPRColorBrightnessFilter new], IPRColorAddFilterWithColor(IPRColorMake(1, 1, 1, 0)) ];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRHalfRed, .01f);
    IPRAssertPixel(out, 24, 24, IPRHalfRed, .01f);
    IPRAssertPixel(out, 39, 39, IPRHalfRed, .01f);
    IPRAssertPixel(out, 23, 32, IPRClear, .01f);
    IPRAssertPixel(out, 40, 32, IPRClear, .01f);
}

// Components clamp to [0, 1]; non-finite values are ignored.
- (void)testModelClampsAndRejectsNonFiniteValues {
    IPRColorAddFilter *add = [IPRColorAddFilter new];
    XCTAssertTrue(IPRColorEqualToColor(add.color, IPRColorMake(0, 0, 0, 0)));
    add.color = IPRColorMake(2, -1, 0.5f, 3);
    XCTAssertTrue(IPRColorEqualToColor(add.color, IPRColorMake(1, 0, 0.5f, 1)));
    add.color = IPRColorMake(NAN, 0, 0, 1);
    XCTAssertTrue(IPRColorEqualToColor(add.color, IPRColorMake(1, 0, 0.5f, 1)));
    IPRColorBrightnessFilter *brightness = [IPRColorBrightnessFilter new];
    XCTAssertEqual(brightness.amount, 0);
    brightness.amount = -3;
    XCTAssertEqual(brightness.amount, -3);
    brightness.amount = INFINITY;
    XCTAssertEqual(brightness.amount, -3);
}

// A parameter change requests a frame and changes the output; an unchanged one does not.
- (void)testParameterChangeRequestsFrame {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRColorAddSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
    IPRColorAddFilter *add = [IPRColorAddFilter new];
    IPRColorBrightnessFilter *brightness = [IPRColorBrightnessFilter new];
    layer.filters = @[ add, brightness ];
    [root addSublayer:layer];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    IPRAssertPixel(out, 32, 32, IPRRed, .01f);
    NSUInteger frames = out.frameCount;
    add.color = IPRColorMake(0, 0, 0, 0);
    brightness.amount = 0;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames, @"no change, no frame");
    add.color = IPRColorMake(0, 1, 0, 1);
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 1);
    IPRAssertPixel(out, 32, 32, simd_make_float4(1, 1, 0, 1), .01f);
    brightness.amount = -1;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 2);
    IPRAssertPixel(out, 32, 32, simd_make_float4(0, 0, 0, 1), .01f);
}

// A field is not color: the layer is not drawn.
- (void)testFieldInputIsRejected {
    IPR_REQUIRE_METAL();
    for (id<IPRFilter> filter in @[ IPRColorAddFilterWithColor(IPRColorMake(1, 0, 0, 1)), IPRBrightnessFilterWithAmount(0.5) ]) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 64, 64);
        IPRSDFLayer *sdf = [IPRSDFLayer new];
        sdf.frame = CGRectMake(8, 8, 48, 48);
        [root addSublayer:sdf];
        sdf.effect = [IPRSDFOutputEffect new];
        [sdf addSublayer:IPRMakeSDFElement(CGRectMake(8, 8, 32, 32), 4, IPRCornerCurveCircular)];
        sdf.filters = @[ filter ];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        IPRAssertPixel(out, 32, 32, IPRClear, .01f);
    }
}

// On a backdrop layer the add maps the capture beneath the window.
- (void)testBackdropCaptureIsMapped {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRColorAddSolidLayer(CGRectMake(0, 0, 64, 64), IPRGreen)];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(24, 24, 16, 16);
    backdrop.filters = @[ IPRColorAddFilterWithColor(IPRColorMake(0.5f, 0, 0, 1)), IPRBrightnessFilterWithAmount(-0.5) ];
    [root addSublayer:backdrop];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, simd_make_float4(0, 0.5f, 0, 1), .01f);
    IPRAssertPixel(out, 24, 24, simd_make_float4(0, 0.5f, 0, 1), .01f);
    IPRAssertPixel(out, 39, 39, simd_make_float4(0, 0.5f, 0, 1), .01f);
    IPRAssertPixel(out, 23, 32, IPRGreen, .01f);
    IPRAssertPixel(out, 40, 32, IPRGreen, .01f);
}

// MARK: - Region evaluation

// Analytic values for colorAdd and colorBrightness across six 16 x 16 RGBA test regions:
// (1, 0, 0, 1), (1, 0, 0, 0.5), (0.5, 0.5, 0.5, 1), (0.6, 0.2, 0.3, 1), clear, and (0.2, 0.4, 0.8, 0.25).
- (void)testColorAddAndBrightnessRegions {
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
        id<IPRFilter> filter;
        simd_float3 deltaRGB;
    } IPRColorAddCase;
    const auto premulAdd = [](IPRColor c) {
        const float a = std::clamp(c.alpha, 0.0f, 1.0f);
        return simd_make_float3(
            std::clamp(c.red, 0.0f, 1.0f) * a,
            std::clamp(c.green, 0.0f, 1.0f) * a,
            std::clamp(c.blue, 0.0f, 1.0f) * a
        );
    };
    const IPRColorAddCase cases[] = {
        {"colorAdd (0.25, 0.5, 0, 1)", IPRColorAddFilterWithColor(IPRColorMake(0.25f, 0.5f, 0, 1)), premulAdd(IPRColorMake(0.25f, 0.5f, 0, 1))},
        {"colorAdd (0.5, 0, 0, 0.5)", IPRColorAddFilterWithColor(IPRColorMake(0.5f, 0, 0, 0.5f)), premulAdd(IPRColorMake(0.5f, 0, 0, 0.5f))},
        {"colorAdd (0, 0, 0.5, 0)", IPRColorAddFilterWithColor(IPRColorMake(0, 0, 0.5f, 0)), premulAdd(IPRColorMake(0, 0, 0.5f, 0))},
        {"colorAdd (1, 1, 1, 1)", IPRColorAddFilterWithColor(IPRColorMake(1, 1, 1, 1)), premulAdd(IPRColorMake(1, 1, 1, 1))},
        {"brightness 0.25", IPRBrightnessFilterWithAmount(0.25), simd_make_float3(0.25f, 0.25f, 0.25f)},
        {"brightness 0.5", IPRBrightnessFilterWithAmount(0.5), simd_make_float3(0.5f, 0.5f, 0.5f)},
        {"brightness 1", IPRBrightnessFilterWithAmount(1), simd_make_float3(1.0f, 1.0f, 1.0f)},
        {"brightness -0.25", IPRBrightnessFilterWithAmount(-0.25), simd_make_float3(-0.25f, -0.25f, -0.25f)},
        {"brightness 2", IPRBrightnessFilterWithAmount(2), simd_make_float3(2.0f, 2.0f, 2.0f)},
        {"brightness 0", IPRBrightnessFilterWithAmount(0), simd_make_float3(0.0f, 0.0f, 0.0f)},
    };
    for (const IPRColorAddCase &testCase : cases) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, width, height);
        IPRLayer *layer = [IPRLayer new];
        layer.frame = root.frame;
        layer.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        layer.filters = @[ testCase.filter ];
        [root addSublayer:layer];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        for (size_t region = 0; region < 6; ++region) {
            simd_float4 actual = [out pixelAtX:region * 16 + 8 y:8];
            const simd_float4 src = quantizedRegions[region];
            simd_float4 expected = simd_make_float4(simd_clamp(src.xyz + testCase.deltaRGB * src.w, 0.0f, 1.0f), src.w);
            XCTAssertTrue(IPRPixelEquals(actual, expected, 2.5f / 255.f),
                @"%s, region %zu: (%.4f, %.4f, %.4f, %.4f), expected (%.4f, %.4f, %.4f, %.4f)", testCase.name, region,
                actual.x, actual.y, actual.z, actual.w, expected.x, expected.y, expected.z, expected.w);
        }
    }
    CGImageRelease(image);
}

@end
