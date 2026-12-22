//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <algorithm>
#include <cmath>
#include <vector>
#import "Bridge/IPRLayerRenderer+Private.h"

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRVibrantColorMatrixFilter.h"
#import "include/IPRColorMatrixFilter.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRSDFLayer.h"
#import "include/IPRPortalLayer.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRGlassBackgroundFilter.h"

/// IPRVibrantColorMatrixFilter: the mapped backdrop over opaque, translucent and empty destinations,
/// the limit and hue preservation, an ordinary layer's coverage, `backdropAware` through surfaces,
/// portal replays and transformed or filtered ancestors, the opacity rule, invalidation, rejected
/// inputs, and matrix evaluation cases.
@interface IPRVibrantColorMatrixTests : XCTestCase
@end

@implementation IPRVibrantColorMatrixTests

- (void)testDirectBackdropMatchesMaterializedOutput {
    IPR_REQUIRE_METAL();
    for (CGFloat scale : {1.0, 2.0, 3.0}) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 96, 80);
        CGImageRef image = IPRCreateTestImage(96, 80, IPRTestImageChecker, 1);
        root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        CGImageRelease(image);
        IPRBackdropLayer *panel = [IPRBackdropLayer new];
        // In place only when the layer allows it and every filter is one-to-one;
        // a second filter that is not keeps the materialized path for comparison.
        panel.allowsInPlaceFiltering = YES;
        [root addSublayer:panel];
        // A later ordinary draw lies outside the filter scissor. It must remain
        // visible when both paths share the target's render encoder.
        IPRLayer *foreground = [IPRLayer new];
        foreground.frame = CGRectMake(83, 68, 8, 8);
        foreground.content = [[IPRSolidColorContent alloc] initWithPixelSize:foreground.bounds.size
            color:simd_make_float4(1, 0, 0, 1)];
        [root addSublayer:foreground];
        IPRVibrantColorMatrixFilter *filter = [IPRVibrantColorMatrixFilter new];
        auto matrix = filter.colorMatrix;
        matrix.m11 = 1.3;
        matrix.m25 = .1;
        matrix.m44 = .7;
        filter.colorMatrix = matrix;
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:scale];
        [h.renderer _setRecordsFrameMetrics:YES];
        for (int variant = 0; variant < 4; ++variant) {
            // Whole points: a backdrop layer maps its whole capture, and on a fractional edge pixel the
            // in-place stage maps the whole destination pixel where the materialized capture covers part.
            panel.frame = CGRectMake(variant == 2 ? -7 : 5, 4, 64, 64);
            panel.clipToBounds = variant == 3;
            panel.opacity = variant == 0 ? 1 : .43;
            filter.preservesHue = variant % 2 == 0;
            filter.clampLimit = variant == 1 ? .6 : 1;
            for (const auto format : {MTLPixelFormatBGRA8Unorm, MTLPixelFormatRGBA16Unorm,
                MTLPixelFormatRGBA16Float, MTLPixelFormatRGBA8Unorm}) {
                h.output.pixelFormat = format;
                panel.filters = @[filter, [IPRIdentityFilter new]];
                // Let the static scene reach raster-cache admission before counting acquisitions.
                for (int frame = 0; frame < 4; ++frame) {
                    [h render];
                }
                IPRTextureReadback *expected = [[IPRTextureReadback alloc] initWithTexture:h.output.texture device:h.device];
                const auto before = [h.renderer _lastFrameMetrics];
                panel.filters = @[filter];
                [h render];
                IPRTextureReadback *actual = [[IPRTextureReadback alloc] initWithTexture:h.output.texture device:h.device];
                float maximum = 0;
                for (NSUInteger y = 0; y < expected.height; ++y) {
                    for (NSUInteger x = 0; x < expected.width; ++x) {
                        maximum = std::max(maximum, simd_reduce_max(simd_abs([expected pixelAtX:x y:y] - [actual pixelAtX:x y:y])));
                    }
                }
                const float copyRounding = std::ldexp(1.0f, -12);
                const bool eightBit = format == MTLPixelFormatBGRA8Unorm || format == MTLPixelFormatRGBA8Unorm;
                if (eightBit) {
                    XCTAssertLessThanOrEqual(std::lround(maximum * 255), 1, @"scale=%g variant=%d format=%lu", scale, variant, (unsigned long)format);
                } else {
                    const float tolerance = format == MTLPixelFormatRGBA16Unorm ? 2.0f / 65535 + copyRounding : 1.0f / 1024;
                    XCTAssertLessThanOrEqual(maximum, tolerance, @"scale=%g variant=%d format=%lu", scale, variant, (unsigned long)format);
                }
                if (variant == 0 && format == MTLPixelFormatBGRA8Unorm && [h.device supportsFamily:MTLGPUFamilyApple2]) {
                    const auto after = [h.renderer _lastFrameMetrics];
                    XCTAssertGreaterThan(before.poolAcquisitions, after.poolAcquisitions);
                    XCTAssertEqual(after.compositePasses, 1);
                    XCTAssertGreaterThan(before.compositePasses, after.compositePasses);
                }
            }
        }
    }
}

- (void)testIdentityPassesTheCaptureThrough {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 16, 16);
    root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size
                                                             color:simd_make_float4(.2, .1, .05, .5)];
    IPRBackdropLayer *layer = [IPRBackdropLayer new];
    layer.frame = root.bounds;
    [root addSublayer:layer];
    IPRIdentityFilter *before = [IPRIdentityFilter new];
    IPRIdentityFilter *after = [IPRIdentityFilter new];
    IPRVibrantColorMatrixFilter *filter = [IPRVibrantColorMatrixFilter new];
    filter.clampLimit = 1;
    layer.filters = @[before, filter, after];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness render];
    XCTAssertEqual(before.capturedTexture, after.capturedTexture);
    filter.clampLimit = .5;
    [harness render];
    XCTAssertNotEqual(before.capturedTexture, after.capturedTexture);
}

static IPRLayer *IPRVibrantSolidLayer(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

/// Six-region test image: straight (1, 0, 0, 1), (1, 0, 0, 0.5), (0.5, 0.5, 0.5, 1),
/// (0.6, 0.2, 0.3, 1), clear, and (0.2, 0.4, 0.8, 0.25) in 16 px columns of a 96 x 16 image.
static CGImageRef IPRCreateRegionsImage(void) {
    static const float regions[6][4] = {
        {1, 0, 0, 1}, {1, 0, 0, 0.5f}, {0.5f, 0.5f, 0.5f, 1}, {0.6f, 0.2f, 0.3f, 1}, {0, 0, 0, 0}, {0.2f, 0.4f, 0.8f, 0.25f},
    };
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
    return image;
}

/// A 96 x 16 scene: `background` beneath an ordinary layer showing `image` and filtered by `filter`.
/// Nil background leaves the target transparent.
static IPRLayer *IPRVibrantScene(IPRVibrantColorMatrixFilter *filter, CGImageRef image, const simd_float4 *background) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 16);
    if (background) {
        [root addSublayer:IPRVibrantSolidLayer(root.frame, *background)];
    }
    IPRLayer *layer = [IPRLayer new];
    layer.frame = root.frame;
    layer.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    layer.filters = @[ filter ];
    [root addSublayer:layer];
    return root;
}

static IPRVibrantColorMatrixFilter *IPRVibrantFilter(IPRColorMatrix matrix, CGFloat limit, BOOL preservesHue) {
    IPRVibrantColorMatrixFilter *filter = [IPRVibrantColorMatrixFilter new];
    filter.colorMatrix = matrix;
    filter.clampLimit = limit;
    filter.preservesHue = preservesHue;
    return filter;
}

// MARK: - Matrix evaluation cases

static simd_float4 IPRExpectedVibrantComposite(
    const simd_float4 *background,
    float coverageAlpha,
    IPRColorMatrix m,
    float clampLimit,
    BOOL preservesHue
) {
    const auto quantize8 = [](float v) {
        return std::round(std::clamp(v, 0.0f, 1.0f) * 255.0f) / 255.0f;
    };
    const simd_float4 d = background
        ? simd_make_float4(quantize8(background->x), quantize8(background->y), quantize8(background->z), quantize8(background->w))
        : simd_make_float4(0, 0, 0, 0);
    const float sourceAlpha = quantize8(coverageAlpha);
    const float divisionFloor = 1e-6f;
    const simd_float3 straight = d.xyz / std::max(d.w, divisionFloor);
    const simd_float4 src = simd_make_float4(straight, d.w);
    const simd_float4 mapped = simd_make_float4(
        m.m11 * src.x + m.m12 * src.y + m.m13 * src.z + m.m14 * src.w + m.m15,
        m.m21 * src.x + m.m22 * src.y + m.m23 * src.z + m.m24 * src.w + m.m25,
        m.m31 * src.x + m.m32 * src.y + m.m33 * src.z + m.m34 * src.w + m.m35,
        m.m41 * src.x + m.m42 * src.y + m.m43 * src.z + m.m44 * src.w + m.m45
    );
    const float alpha = std::clamp(mapped.w, 0.0f, 1.0f);
    simd_float4 r = simd_make_float4(mapped.xyz * alpha, alpha) * sourceAlpha;
    if (clampLimit > 0.0f) {
        simd_float3 unpremultiplied = r.xyz / std::max(r.w, divisionFloor);
        if (preservesHue) {
            const float peak = std::max({unpremultiplied.x, unpremultiplied.y, unpremultiplied.z});
            if (peak > clampLimit) {
                unpremultiplied *= (clampLimit / peak);
            }
        } else {
            unpremultiplied = simd_clamp(unpremultiplied, -0.75f, clampLimit);
        }
        r = simd_make_float4(unpremultiplied * r.w, r.w);
    }
    const simd_float4 clamped = simd_clamp(r, 0.0f, 1.0f);
    return simd_clamp(clamped + d * (1.0f - clamped.w), 0.0f, 1.0f);
}

// Analytic vibrant color-matrix evaluation over background test regions (with clampLimit and
// preservesHue where noted).
- (void)testVibrantColorMatrixReferenceCases {
    IPR_REQUIRE_METAL();
    CGImageRef image = IPRCreateRegionsImage();
    static const float regionAlphas[6] = {1.0f, 0.5f, 1.0f, 1.0f, 0.0f, 0.25f};
    const simd_float4 opaque = simd_make_float4(0.8f, 0.2f, 0.1f, 1);                     // A
    const simd_float4 translucent = simd_make_float4(0.1f, 0.2f, 0.4f, 0.5f);              // T: straight (0.2, 0.4, 0.8, 0.5)
    IPRColorMatrix identity = IPRColorMatrixIdentity;
    IPRColorMatrix greenBias = identity;
    greenBias.m25 = 0.5f;
    IPRColorMatrix alphaHalf = identity;
    alphaHalf.m44 = 0.5f;
    IPRColorMatrix alphaBias = identity;
    alphaBias.m45 = 0.5f;
    IPRColorMatrix redTwice = identity;
    redTwice.m11 = 2;
    IPRColorMatrix rgbTwice = identity;
    rgbTwice.m11 = rgbTwice.m22 = rgbTwice.m33 = 2;
    IPRColorMatrix rgbHalf = identity;
    rgbHalf.m11 = rgbHalf.m22 = rgbHalf.m33 = 0.5f;
    typedef struct {
        const char *name;
        IPRColorMatrix matrix;
        CGFloat limit;
        BOOL preservesHue;
        const simd_float4 *background;
    } IPRVibrantCase;
    const IPRVibrantCase cases[] = {
        {"identity over A", identity, 0, NO, &opaque},
        {"green bias 0.5 over A", greenBias, 0, NO, &opaque},
        {"alpha bias 0.5 over A", alphaBias, 0, NO, &opaque},
        {"alpha x0.5 over A", alphaHalf, 0, NO, &opaque},
        {"rgb x0.5 over A", rgbHalf, 0, NO, &opaque},
        {"red x2 over A, limit 1", redTwice, 1, NO, &opaque},
        {"red x2 over A, limit 1 preserving hue", redTwice, 1, YES, &opaque},
        {"identity over T", identity, 0, NO, &translucent},
        {"green bias 0.5 over T", greenBias, 0, NO, &translucent},
        {"alpha x0.5 over T", alphaHalf, 0, NO, &translucent},
        {"alpha bias 0.5 over T", alphaBias, 0, NO, &translucent},
        {"rgb x2 over T, limit 1", rgbTwice, 1, NO, &translucent},
        {"rgb x2 over T, limit 1 preserving hue", rgbTwice, 1, YES, &translucent},
        {"identity over nothing", identity, 0, NO, NULL},
        {"green bias 0.5 over nothing", greenBias, 0, NO, NULL},
        {"alpha bias 0.5 over nothing", alphaBias, 0, NO, NULL},
    };
    for (const IPRVibrantCase &testCase : cases) {
        IPRLayer *root = IPRVibrantScene(IPRVibrantFilter(testCase.matrix, testCase.limit, testCase.preservesHue), image, testCase.background);
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        for (size_t region = 0; region < 6; ++region) {
            simd_float4 actual = [out pixelAtX:region * 16 + 8 y:8];
            simd_float4 expected = IPRExpectedVibrantComposite(
                testCase.background, regionAlphas[region], testCase.matrix, (float)testCase.limit, testCase.preservesHue
            );
            XCTAssertTrue(IPRPixelEquals(actual, expected, 2.5f / 255.f),
                @"%s, region %zu: (%.4f, %.4f, %.4f, %.4f), expected (%.4f, %.4f, %.4f, %.4f)", testCase.name, region,
                actual.x, actual.y, actual.z, actual.w, expected.x, expected.y, expected.z, expected.w);
        }
    }
    CGImageRelease(image);
}

// MARK: - Semantics

// On a backdrop layer the whole capture is mapped.
- (void)testBackdropLayerMapsTheWholeCapture {
    IPR_REQUIRE_METAL();
    IPRColorMatrix swap = IPRColorMatrixIdentity;         // red <-> green
    swap.m11 = 0;
    swap.m12 = 1;
    swap.m21 = 1;
    swap.m22 = 0;
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRVibrantSolidLayer(root.frame, IPRGreen)];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(16, 16, 32, 32);
    backdrop.filters = @[ IPRVibrantFilter(swap, 0, NO) ];
    [root addSublayer:backdrop];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRRed, .01f);
    IPRAssertPixel(out, 8, 8, IPRGreen, .01f);
}

// On an ordinary layer the mapped backdrop fills the layer's coverage: its content and sublayers'
// alpha scales it, their color plays no part, and they are not drawn themselves.
- (void)testCoverageShapesTheMappedBackdrop {
    IPR_REQUIRE_METAL();
    IPRColorMatrix swap = IPRColorMatrixIdentity;
    swap.m11 = 0;
    swap.m12 = 1;
    swap.m21 = 1;
    swap.m22 = 0;
    for (BOOL backdropAware : {NO, YES}) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 64, 64);
        [root addSublayer:IPRVibrantSolidLayer(root.frame, IPRGreen)];
        IPRLayer *layer = [IPRLayer new];
        layer.frame = CGRectMake(16, 16, 32, 32);
        IPRVibrantColorMatrixFilter *filter = IPRVibrantFilter(swap, 0, NO);
        filter.backdropAware = backdropAware;
        layer.filters = @[ filter ];
        IPRLayer *coverage =
            IPRVibrantSolidLayer(CGRectMake(8, 8, 16, 16), simd_make_float4(0, 0, 0.5f, 0.5f));
        [layer addSublayer:coverage];
        [root addSublayer:layer];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
        IPRTestOutput *out = [harness render];
        IPRAssertPixel(out, 32, 32, simd_make_float4(0.5f, 0.5f, 0, 1), .01f); // half red over green
        IPRAssertPixel(out, 20, 20, IPRGreen, .01f);                           // outside the coverage
        IPRAssertPixel(out, 44, 44, IPRGreen, .01f);
        // A layer whose subtree produces nothing draws nothing.
        coverage.frame = CGRectMake(8, 8, 0, 0);
        out = [harness render];
        IPRAssertPixel(out, 32, 32, IPRGreen, .01f);
    }
}

// The layer's own content is coverage too; nothing is drawn where the backdrop is transparent and the
// matrix adds no alpha.
- (void)testOrdinaryLayerMapsWhatLiesBeneath {
    IPR_REQUIRE_METAL();
    IPRColorMatrix invert = IPRColorMatrixIdentity;
    invert.m11 = invert.m22 = invert.m33 = -1;
    invert.m15 = invert.m25 = invert.m35 = 1;
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRVibrantSolidLayer(CGRectMake(0, 0, 32, 64), IPRBlue)];
    IPRLayer *layer = IPRVibrantSolidLayer(CGRectMake(16, 16, 32, 32), IPRRed);
    IPRVibrantColorMatrixFilter *filter = IPRVibrantFilter(invert, 0, NO);
    layer.filters = @[ filter ];
    [root addSublayer:layer];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [harness render];
    IPRAssertPixel(out, 24, 32, simd_make_float4(1, 1, 0, 1), .01f); // inverted blue, not inverted red
    IPRAssertPixel(out, 40, 32, IPRClear, .01f);                     // a transparent backdrop maps to nothing
    IPRAssertPixel(out, 8, 32, IPRBlue, .01f);
    // Among other filters of an ordinary layer the matrix is not built and the layer draws nothing.
    layer.filters = @[ filter, [IPRIdentityFilter new] ];
    out = [harness render];
    IPRAssertPixel(out, 24, 32, IPRBlue, .01f);
    IPRAssertPixel(out, 40, 32, IPRClear, .01f);
}

// The limit clamps each straight channel to [-0.75, clampLimit], or scales all three together.
- (void)testLimitAndHuePreservation {
    IPR_REQUIRE_METAL();
    IPRColorMatrix gain = IPRColorMatrixIdentity;
    gain.m11 = 2;
    gain.m22 = 1.5f;
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 32, 32);
    [root addSublayer:IPRVibrantSolidLayer(root.frame, simd_make_float4(0.4f, 0.4f, 0.2f, 1))];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = root.frame;
    IPRVibrantColorMatrixFilter *filter = IPRVibrantFilter(gain, 0.5, NO);
    backdrop.filters = @[ filter ];
    [root addSublayer:backdrop];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(0.5f, 0.5f, 0.2f, 1), .01f);        // (0.8, 0.6, 0.2) cut at 0.5
    filter.preservesHue = YES;
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(0.5f, 0.375f, 0.125f, 1), .01f);    // scaled by 0.5 / 0.8
    filter.clampLimit = 0;
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(0.8f, 0.6f, 0.2f, 1), .01f);
    IPRColorMatrix negative = IPRColorMatrixIdentity;
    negative.m11 = -1;
    filter.colorMatrix = negative;
    filter.clampLimit = 0.5;
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(0, 0.4f, 0.2f, 1), .01f);           // -0.4 stores as 0 and is not raised by the limit
}

// Model bounds and invalidation.
- (void)testModelAndInvalidation {
    IPR_REQUIRE_METAL();
    IPRVibrantColorMatrixFilter *filter = [IPRVibrantColorMatrixFilter new];
    XCTAssertTrue(IPRColorMatrixEqualToMatrix(filter.colorMatrix, IPRColorMatrixIdentity));
    XCTAssertFalse(filter.backdropAware);
    XCTAssertEqual(filter.clampLimit, 0);
    XCTAssertFalse(filter.preservesHue);
    filter.clampLimit = -1;
    XCTAssertEqual(filter.clampLimit, 0);
    filter.clampLimit = INFINITY;
    XCTAssertEqual(filter.clampLimit, 0);
    IPRColorMatrix invalid = IPRColorMatrixIdentity;
    invalid.m12 = NAN;
    filter.colorMatrix = invalid;
    XCTAssertTrue(IPRColorMatrixEqualToMatrix(filter.colorMatrix, IPRColorMatrixIdentity));

    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRVibrantSolidLayer(root.frame, IPRGreen)];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(16, 16, 32, 32);
    backdrop.filters = @[ filter ];
    [root addSublayer:backdrop];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    IPRAssertPixel(out, 32, 32, IPRGreen, .01f);
    NSUInteger frames = out.frameCount;
    filter.colorMatrix = IPRColorMatrixIdentity;
    filter.clampLimit = 0;
    filter.preservesHue = NO;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames, @"no change, no frame");
    IPRColorMatrix swap = IPRColorMatrixIdentity;
    swap.m11 = 0;
    swap.m12 = 1;
    swap.m21 = 1;
    swap.m22 = 0;
    filter.colorMatrix = swap;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 1);
    IPRAssertPixel(out, 32, 32, IPRRed, .01f);
    filter.clampLimit = 0.5;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 2);
    IPRAssertPixel(out, 32, 32, simd_make_float4(0.5f, 0, 0, 1), .01f);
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
    sdf.filters = @[ IPRVibrantFilter(IPRColorMatrixIdentity, 0, NO) ];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRClear, .01f);
}

// MARK: - Content vibrancy

/// Light-mode bar-item vibrancy matrix: gain 0.3125 and offset -0.25 on red, green, and blue.
static IPRColorMatrix IPRBarLightMatrix(void) {
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.3125f;
    matrix.m15 = matrix.m25 = matrix.m35 = -0.25f;
    return matrix;
}

/// Expected value at level `level` of a backdrop mapped by `IPRBarLightMatrix`, in 8-bit levels.
static double IPRBarLightLevel(double level) {
    return std::max(0.0, 0.3125 * level - 0.25 * 255);
}

/// An ordinary layer drawing `matrix` over white coverage: one sublayer filling it, or, with `split`,
/// two filling its halves. Glyphs are drawn white at alpha one for vibrant coverage.
static IPRLayer *IPRVibrantGlyphLayer(CGRect frame, IPRColorMatrix matrix, BOOL backdropAware, BOOL split) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    IPRVibrantColorMatrixFilter *filter = IPRVibrantFilter(matrix, 0, NO);
    filter.backdropAware = backdropAware;
    layer.filters = @[ filter ];
    const CGFloat width = frame.size.width;
    const CGFloat height = frame.size.height;
    if (split) {
        [layer addSublayer:IPRVibrantSolidLayer(CGRectMake(0, 0, width / 2, height), IPRWhite)];
        [layer addSublayer:IPRVibrantSolidLayer(CGRectMake(width / 2, 0, width / 2, height), IPRWhite)];
    } else {
        [layer addSublayer:IPRVibrantSolidLayer(CGRectMake(0, 0, width, height), IPRWhite)];
    }
    return layer;
}

/// The red level of the output at (x, y).
static double IPRLevelAt(IPRTestOutput *out, NSUInteger x, NSUInteger y) {
    return [out pixelAtX:x y:y].x * 255;
}

static IPRLayer *IPRGreyRoot(CGSize size, double level) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, size.width, size.height);
    const float value = (float)(level / 255);
    [root addSublayer:IPRVibrantSolidLayer(root.frame, simd_make_float4(value, value, value, 1))];
    return root;
}

/// A group drawn into a surface of its own: a red-green swap, which leaves grey unchanged (a matrix
/// that is not diagonal does not fold into its subtree).
static IPRLayer *IPRSurfaceGroup(CGRect frame) {
    IPRLayer *group = [IPRLayer new];
    group.frame = frame;
    IPRColorMatrixFilter *swap = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = 0;
    matrix.m12 = 1;
    matrix.m21 = 1;
    matrix.m22 = 0;
    swap.colorMatrix = matrix;
    group.filters = @[ swap ];
    return group;
}

- (void)testBarTitleMixesOpacityLinearly {
    IPR_REQUIRE_METAL();
    for (BOOL split : {NO, YES}) {
        IPRLayer *root = IPRGreyRoot(CGSizeMake(48, 32), 252);
        IPRLayer *title = IPRVibrantGlyphLayer(CGRectMake(8, 8, 32, 16), IPRBarLightMatrix(), YES, split);
        [root addSublayer:title];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
        const double mapped = IPRBarLightLevel(252);
        for (double opacity : {1.0, 0.8, 0.6, 0.4, 0.2}) {
            title.opacity = opacity;
            IPRTestOutput *out = [harness render];
            const double expected = 252 + opacity * (mapped - 252);
            XCTAssertEqualWithAccuracy(
                IPRLevelAt(out, 48, 32), expected, 1.5, @"opacity %g split %d", opacity, split
            );
            XCTAssertEqualWithAccuracy(IPRLevelAt(out, 4, 4), 252, 1, @"outside the title");
        }
    }
}

// Inside a surface, `backdropAware` maps the backdrop composited through every surface beneath; without it
// the matrix maps the surface's own destination, transparent here, and the title draws nothing.
- (void)testBackdropAwareReadsThroughSurfaces {
    IPR_REQUIRE_METAL();
    for (BOOL backdropAware : {NO, YES}) {
        IPRLayer *root = IPRGreyRoot(CGSizeMake(64, 48), 252);
        IPRLayer *group = IPRSurfaceGroup(root.bounds);
        [group addSublayer:IPRVibrantGlyphLayer(
                               CGRectMake(8, 8, 48, 32), IPRBarLightMatrix(), backdropAware, NO
                           )];
        [root addSublayer:group];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        const double expected = backdropAware ? IPRBarLightLevel(252) : 252;
        XCTAssertEqualWithAccuracy(
            IPRLevelAt(out, 32, 24), expected, 1.5, @"backdropAware %d", backdropAware
        );
    }
}

// Inside a surface the layer's opacity mixes linearly too, regardless of its sublayers or backend,
// preserving opacity across both programmable-blending and filter-chain paths. Opacity zero draws
// nothing.
- (void)testOpacityInsideASurface {
    IPR_REQUIRE_METAL();
    const double mapped = IPRBarLightLevel(252);
    // 0: one sublayer; 1: two sublayers; 2: one sublayer drawn into a surface of its own.
    for (int variant = 0; variant < 3; ++variant) {
        IPRLayer *root = IPRGreyRoot(CGSizeMake(64, 48), 252);
        IPRLayer *group = IPRSurfaceGroup(root.bounds);
        IPRLayer *title =
            IPRVibrantGlyphLayer(CGRectMake(8, 8, 48, 32), IPRBarLightMatrix(), YES, variant == 1);
        if (variant == 2) {
            title = [IPRLayer new];
            title.frame = CGRectMake(8, 8, 48, 32);
            IPRVibrantColorMatrixFilter *filter = IPRVibrantFilter(IPRBarLightMatrix(), 0, NO);
            filter.backdropAware = YES;
            title.filters = @[ filter ];
            IPRLayer *glyph = IPRVibrantSolidLayer(CGRectMake(0, 0, 48, 32), IPRWhite);
            glyph.filters = IPRSurfaceGroup(CGRectZero).filters;
            [title addSublayer:glyph];
        }
        [group addSublayer:title];
        [root addSublayer:group];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
        for (double opacity : {1.0, 0.6, 0.2}) {
            title.opacity = opacity;
            IPRTestOutput *out = [harness render];
            const double expected = 252 + opacity * (mapped - 252);
            XCTAssertEqualWithAccuracy(
                IPRLevelAt(out, 32, 24), expected, 1.5, @"opacity %g variant %d", opacity, variant
            );
        }
        title.opacity = 0;
        XCTAssertEqualWithAccuracy(IPRLevelAt([harness render], 32, 24), 252, 1, @"variant %d", variant);
    }
}

// A portal's replay draws the vibrant layer where the portal is, over what lies beneath the portal,
// with the source hidden.
- (void)testPortalReplayMapsTheBackdropAtTheReplay {
    IPR_REQUIRE_METAL();
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;
    matrix.m15 = matrix.m25 = matrix.m35 = 0.25f;
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 48);
    [root addSublayer:IPRVibrantSolidLayer(
                          CGRectMake(0, 0, 64, 48), simd_make_float4(252 / 255.f, 252 / 255.f, 252 / 255.f, 1)
                      )];
    [root addSublayer:IPRVibrantSolidLayer(
                          CGRectMake(64, 0, 64, 48), simd_make_float4(32 / 255.f, 32 / 255.f, 32 / 255.f, 1)
                      )];
    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(0, 0, 64, 48);
    IPRLayer *title = IPRVibrantGlyphLayer(CGRectMake(8, 8, 48, 32), matrix, YES, NO);
    [source addSublayer:title];
    [root addSublayer:source];
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(64, 0, 64, 48);
    portal.sourceLayer = source;
    portal.hidesSourceLayer = YES;
    [root addSublayer:portal];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    IPRTestOutput *out = [harness render];
    const double mapped = 0.5 * 32 + 0.25 * 255;
    XCTAssertEqualWithAccuracy(IPRLevelAt(out, 64, 48), 252, 1, @"the hidden source");
    XCTAssertEqualWithAccuracy(IPRLevelAt(out, 192, 48), mapped, 1.5, @"the replay over the dark half");
    // The replay keeps the layer's opacity.
    title.opacity = 0.5;
    out = [harness render];
    XCTAssertEqualWithAccuracy(
        IPRLevelAt(out, 192, 48), 32 + 0.5 * (mapped - 32), 1.5, @"the replay at half opacity"
    );
}

// Under a blurred, scaled or rotated ancestor the layer maps the backdrop beneath it.
- (void)testFilteredAndTransformedAncestors {
    IPR_REQUIRE_METAL();
    const double mapped = IPRBarLightLevel(252);
    for (int variant = 0; variant < 3; ++variant) {
        IPRLayer *root = IPRGreyRoot(CGSizeMake(128, 128), 252);
        IPRLayer *ancestor = [IPRLayer new];
        ancestor.frame = CGRectMake(24, 24, 80, 80);
        if (variant == 0) {
            IPRBlurFilter *blur = [IPRBlurFilter new];
            blur.radius = 2;
            ancestor.filters = @[ blur ];
        } else if (variant == 1) {
            ancestor.transform = CATransform3DMakeScale(1.25, 1.25, 1);
        } else {
            ancestor.transform = CATransform3DMakeRotation(M_PI / 6, 0, 0, 1);
        }
        [ancestor addSublayer:IPRVibrantGlyphLayer(CGRectMake(10, 10, 60, 60), IPRBarLightMatrix(), YES, NO)];
        [root addSublayer:ancestor];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        XCTAssertEqualWithAccuracy(IPRLevelAt(out, 64, 64), mapped, 2, @"variant %d", variant);
        XCTAssertEqualWithAccuracy(IPRLevelAt(out, 4, 4), 252, 1, @"variant %d", variant);
    }
}

// A backdrop-aware layer drawn after another takes the earlier layer's output into its backdrop.
- (void)testLaterVibrantLayerReadsEarlierVibrantOutput {
    IPR_REQUIRE_METAL();
    IPRColorMatrix glow = IPRColorMatrixIdentity;
    glow.m11 = glow.m22 = glow.m33 = 2;
    glow.m15 = glow.m25 = glow.m35 = 0.25f;
    IPRLayer *root = IPRGreyRoot(CGSizeMake(64, 48), 252);
    [root addSublayer:IPRVibrantGlyphLayer(CGRectMake(8, 8, 48, 32), IPRBarLightMatrix(), YES, NO)];
    IPRVibrantColorMatrixFilter *glowFilter = IPRVibrantFilter(glow, 1, NO);
    glowFilter.backdropAware = YES;
    IPRLayer *glowLayer = IPRVibrantSolidLayer(CGRectMake(0, 0, 64, 48), IPRWhite);
    glowLayer.filters = @[ glowFilter ];
    [root addSublayer:glowLayer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    const double title = IPRBarLightLevel(252);
    XCTAssertEqualWithAccuracy(IPRLevelAt(out, 32, 24), std::min(255.0, 2 * title + 0.25 * 255), 1.5);
    XCTAssertEqualWithAccuracy(
        IPRLevelAt(out, 4, 4), 255, 1, @"the glow limited to one over the bare backdrop"
    );
}

/// A backdrop layer that replaces what lies beneath it with mid grey: a stand-in for a glass platter, a
/// backdrop whose output the later vibrant layers must see.
static IPRBackdropLayer *IPRGreyPlatter(CGRect frame) {
    IPRBackdropLayer *platter = [IPRBackdropLayer new];
    platter.frame = frame;
    IPRColorMatrixFilter *grey = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = matrix.m22 = matrix.m33 = 0;
    matrix.m15 = matrix.m25 = matrix.m35 = 0.5f;
    grey.colorMatrix = matrix;
    platter.filters = @[ grey ];
    return platter;
}

// A backdrop-aware vibrant layer drawn after a backdrop layer (bar items over a glass platter)
// maps the backdrop layer's output, not what lies beneath it: as a sibling, inside the same container,
// inside a container drawn into a surface, in a portal's replay of the container, and as a cousin.
- (void)testVibrantLayerMapsAnEarlierBackdropOutput {
    IPR_REQUIRE_METAL();
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;
    matrix.m15 = matrix.m25 = matrix.m35 = 0.25f;
    const double overPlatter = 0.5 * 127.5 + 0.25 * 255;
    for (int variant = 0; variant < 5; ++variant) {
        IPRLayer *root = IPRGreyRoot(CGSizeMake(128, 64), 0);
        IPRLayer *container = [IPRLayer new];
        container.frame = CGRectMake(0, 0, 64, 64);
        if (variant == 2) {
            container.filters = IPRSurfaceGroup(CGRectZero).filters;
        }
        IPRBackdropLayer *platter = IPRGreyPlatter(CGRectMake(4, 4, 56, 56));
        IPRLayer *title = IPRVibrantGlyphLayer(CGRectMake(16, 16, 32, 32), matrix, YES, NO);
        if (variant == 0) {
            [root addSublayer:platter];
            [root addSublayer:title];
        } else if (variant == 4) {
            IPRLayer *item = [IPRLayer new];
            item.frame = container.bounds;
            [item addSublayer:title];
            [container addSublayer:platter];
            [container addSublayer:item];
            [root addSublayer:container];
        } else {
            [container addSublayer:platter];
            [container addSublayer:title];
            [root addSublayer:container];
        }
        if (variant == 3) {
            IPRPortalLayer *portal = [IPRPortalLayer new];
            portal.frame = CGRectMake(64, 0, 64, 64);
            portal.sourceLayer = container;
            portal.hidesSourceLayer = YES;
            [root addSublayer:portal];
        }
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:2] render];
        const NSUInteger x = variant == 3 ? 192 : 64;
        XCTAssertEqualWithAccuracy(
            IPRLevelAt(out, x, 64), overPlatter, 1.5, @"variant %d: the title over the platter", variant
        );
        XCTAssertEqualWithAccuracy(
            IPRLevelAt(out, x - 48, 64), 127.5, 1.5, @"variant %d: the platter", variant
        );
    }
}

/// A glass platter over `frame`: an SDF rounded rectangle as its shape (kept out of its parent's
/// drawing), a light blur and a white face tint.
static IPRBackdropLayer *IPRGlassPlatter(CGRect frame) {
    IPRBackdropLayer *platter = [IPRBackdropLayer new];
    platter.frame = frame;
    IPRSDFLayer *shape = [IPRSDFLayer new];
    shape.effect = [IPRSDFOutputEffect new];
    shape.frame = platter.bounds;
    shape.compositesInParent = NO;
    [shape addSublayer:IPRMakeSDFElement(platter.bounds, 12, IPRCornerCurveCircular)];
    [platter addSublayer:shape];
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    glass.shape = shape;
    auto blur = glass.blur;
    blur.radius = 2;
    blur.widths = (IPRBlurWidths){1, 1, 1, 1};
    glass.blur = blur;
    glass.face = {{1.03, .4, 1.2}, {1, 1, 1, .2}, 1};
    platter.filters = @[ glass ];
    return platter;
}

// The same over a glass platter: the title maps the glass's output, read from the frame drawn without it.
- (void)testVibrantLayerMapsAnEarlierGlassOutput {
    IPR_REQUIRE_METAL();
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;
    for (int variant = 0; variant < 4; ++variant) {
        IPRLayer *root = IPRGreyRoot(CGSizeMake(64, 64), 0);
        IPRLayer *container = [IPRLayer new];
        container.frame = root.bounds;
        if (variant == 2) {
            container.filters = IPRSurfaceGroup(CGRectZero).filters;
        }
        IPRBackdropLayer *platter = IPRGlassPlatter(CGRectMake(4, 4, 56, 56));
        IPRLayer *title = IPRVibrantGlyphLayer(CGRectMake(16, 16, 32, 32), matrix, YES, NO);
        IPRLayer *item = [IPRLayer new];
        item.frame = container.bounds;
        [item addSublayer:title];
        if (variant == 0) {
            [root addSublayer:platter];
            [root addSublayer:item];
        } else {
            [container addSublayer:platter];
            [container addSublayer:(variant == 3 ? item : title)];
            [root addSublayer:container];
        }
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
        title.opacity = 0;
        const double glass = IPRLevelAt([harness render], 64, 64);
        XCTAssertGreaterThan(glass, 8, @"variant %d: the glass over black is lighter than black", variant);
        title.opacity = 1;
        const double expected = 0.5 * glass;
        IPRTestOutput *out = [harness render];
        XCTAssertEqualWithAccuracy(IPRLevelAt(out, 64, 64), expected, 1.5, @"variant %d", variant);
    }
}

// A symbol-sized vibrant coverage layer (`allowsEdgeAntialiasing`, fractional vertical placement,
// coverage flush with its raster's horizontal edges) replayed through a scaled portal platter
// (`drawDeferredProjection`) preserves its outer texels on all four sides instead of clipping a
// texel at each edge.
- (void)testProjectedPortalReplayPreservesVibrantSymbolEdges {
    IPR_REQUIRE_METAL();
    const double mapped = IPRBarLightLevel(252);
    IPRLayer *root = IPRGreyRoot(CGSizeMake(96, 96), 252);

    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(30, 30, 36, 36);
    IPRLayer *glyph = [IPRLayer new];
    glyph.frame = CGRectMake(8, 15.833333, 20, 4.5);
    glyph.allowsEdgeAntialiasing = YES;
    std::vector<uint8_t> whitePixels(40 * 9 * 4, 255);
    CGColorSpaceRef colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef bitmap = CGBitmapContextCreate(
        whitePixels.data(), 40, 9, 8, 40 * 4, colorSpace, kCGImageAlphaPremultipliedLast
    );
    CGImageRef glyphImage = CGBitmapContextCreateImage(bitmap);
    CGContextRelease(bitmap);
    CGColorSpaceRelease(colorSpace);
    IPRLayerImageContent *glyphContent = [[IPRLayerImageContent alloc] initWithCGImage:glyphImage];
    glyphContent.scale = 2;
    CGImageRelease(glyphImage);
    glyph.content = glyphContent;
    IPRVibrantColorMatrixFilter *filter = IPRVibrantFilter(IPRBarLightMatrix(), 0, NO);
    filter.backdropAware = YES;
    glyph.filters = @[ filter ];
    [source addSublayer:glyph];
    [root addSublayer:source];

    IPRLayer *platter = [IPRLayer new];
    platter.frame = CGRectMake(30, 30, 36, 36);
    platter.transform = CATransform3DMakeScale(41.0 / 37.0, 41.0 / 37.0, 1);
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = platter.bounds;
    portal.sourceLayer = source;
    portal.hidesSourceLayer = YES;
    [platter addSublayer:portal];
    [root addSublayer:platter];

    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:2] render];
    // Centered at (96, 96) px and scaled by 41 / 37: x covers [73.84, 118.16] px and y covers
    // [91.20, 101.17] px, so texels x = 74 and x = 117 are fully inside the coverage while rows
    // y = 91 (~104 vs 148 if rasterRoundRect drops row 0, or 252 if the projection apron is missing)
    // and y = 100 (~59 vs 148 if the bottom texel is clipped) keep their fractional edge texels.
    XCTAssertEqualWithAccuracy(IPRLevelAt(out, 74, 96), mapped, 2.0, @"leftmost vibrant texel preserved");
    XCTAssertEqualWithAccuracy(IPRLevelAt(out, 117, 96), mapped, 2.0, @"rightmost vibrant texel preserved");
    XCTAssertLessThan(IPRLevelAt(out, 96, 91), 120.0, @"fractional top edge texel preserved");
    XCTAssertLessThan(IPRLevelAt(out, 96, 100), 80.0, @"fractional bottom edge texel preserved");
    XCTAssertEqualWithAccuracy(IPRLevelAt(out, 72, 96), 252, 1.0, @"outside left edge");
    XCTAssertEqualWithAccuracy(IPRLevelAt(out, 119, 96), 252, 1.0, @"outside right edge");
}

@end
