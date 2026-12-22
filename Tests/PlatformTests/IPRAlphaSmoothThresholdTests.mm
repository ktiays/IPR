//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <cmath>
#include <utility>
#include <vector>

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRAlphaSmoothThresholdFilter.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRSDFLayer.h"

/// IPRAlphaSmoothThresholdFilter: gain curve verification, GPU evaluation on an alpha ramp,
/// per-texel sampling, range and amount bounds, color, invalidation, rejected inputs, chains, and backdrops.
@interface IPRAlphaSmoothThresholdTests : XCTestCase
@end

@implementation IPRAlphaSmoothThresholdTests

// MARK: - The curve

static double IPRSmoothBias(double x, double gain) {
    return x / ((1 / gain - 2) * (1 - x) + 1);
}

/// The output for alpha `alpha` (see IPRAlphaSmoothThresholdFilter.h).
static double IPRSmoothThreshold(double alpha, double start, double end, double amount) {
    if (start == end) {
        return 0;
    }
    const double t = fmin(fmax((alpha - start) / (end - start), 0.0), 1.0);
    const double gain = fmin(fmax(amount, 0.0), 1.0);
    if (gain <= 0) {
        return t > 0.5 ? 1 : 0;
    }
    if (gain >= 1) {
        return (t > 0 && t < 1) ? 0.5 : 0;
    }
    return t < 0.5 ? IPRSmoothBias(2 * t, gain) / 2 : 1 - IPRSmoothBias(2 - 2 * t, gain) / 2;
}

static IPRLayer *IPRSmoothSolidLayer(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

static IPRAlphaSmoothThresholdFilter *IPRSmoothFilter(CGFloat start, CGFloat end, CGFloat amount, IPRColor color) {
    IPRAlphaSmoothThresholdFilter *filter = [IPRAlphaSmoothThresholdFilter new];
    filter.start = start;
    filter.end = end;
    filter.amount = amount;
    filter.color = color;
    return filter;
}

/// A 256 x 8 image whose alpha rises by one 8-bit step per column.
static CGImageRef IPRCreateAlphaRamp(void) {
    const size_t width = 256, height = 8;
    std::vector<uint8_t> pixels(width * height * 4);
    for (size_t y = 0; y < height; ++y) {
        for (size_t x = 0; x < width; ++x) {
            uint8_t *p = pixels.data() + (y * width + x) * 4;
            p[0] = (uint8_t)lround(0.2 * x);
            p[1] = (uint8_t)lround(0.4 * x);
            p[2] = (uint8_t)lround(0.8 * x);
            p[3] = (uint8_t)x;
        }
    }
    CGColorSpaceRef colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef bitmap = CGBitmapContextCreate(pixels.data(), width, height, 8, width * 4, colorSpace, kCGImageAlphaPremultipliedLast);
    CGImageRef image = CGBitmapContextCreateImage(bitmap);
    CGContextRelease(bitmap);
    CGColorSpaceRelease(colorSpace);
    return image;
}

// Verifies the analytic Schlick gain smooth-threshold curve across ranges, gains, symmetries,
// endpoint clamping, and premultiplied color scaling.
- (void)testSmoothThresholdCurveSamples {
    // Gain 0.5 reduces to the linear ramp saturate((alpha - start) / (end - start)).
    const std::pair<double, double> linearRanges[] = {
        {0.25, 0.75}, {0.3, 0.7}, {0.7, 0.3}, {0.0, 1.0}, {0.4, 1.5}, {-0.5, 0.5}, {0.3, 0.75}, {0.25, 0.7},
    };
    for (const auto &[start, end] : linearRanges) {
        for (int k = 0; k <= 16; ++k) {
            const double alpha = (k == 16 ? 511 : 32 * k) / 511.0;
            const double t = fmin(fmax((alpha - start) / (end - start), 0.0), 1.0);
            XCTAssertEqualWithAccuracy(IPRSmoothThreshold(alpha, start, end, 0.5), t, 1e-12,
                @"[%.2f, %.2f] at alpha %.3f", start, end, alpha);
        }
    }

    // Empty range always produces zero.
    for (int k = 0; k <= 16; ++k) {
        XCTAssertEqual(IPRSmoothThreshold(k / 16.0, 0.5, 0.5, 0.5), 0.0);
    }

    // Extreme and out-of-range gains clamp to the hard step (<= 0) and flat interior (>= 1).
    for (int k = 0; k <= 16; ++k) {
        const double alpha = (k == 16 ? 511 : 32 * k) / 511.0;
        const double t = fmin(fmax((alpha - 0.3) / 0.4, 0.0), 1.0);
        const double step = t > 0.5 ? 1.0 : 0.0;
        const double flat = (t > 0.0 && t < 1.0) ? 0.5 : 0.0;
        XCTAssertEqual(IPRSmoothThreshold(alpha, 0.3, 0.7, 0.0), step);
        XCTAssertEqual(IPRSmoothThreshold(alpha, 0.3, 0.7, -0.5), step);
        XCTAssertEqual(IPRSmoothThreshold(alpha, 0.3, 0.7, 1.0), flat);
        XCTAssertEqual(IPRSmoothThreshold(alpha, 0.3, 0.7, 2.0), flat);
    }

    // Non-linear Schlick gain curves: endpoints, midpoint, exact quarter-point identity
    // gain(0.25, g) == g / 2, odd symmetry around 0.5, and monotonicity.
    for (double gain : {0.1, 0.25, 0.5, 0.75, 0.9}) {
        XCTAssertEqualWithAccuracy(IPRSmoothThreshold(0.3, 0.3, 0.7, gain), 0.0, 1e-12);
        XCTAssertEqualWithAccuracy(IPRSmoothThreshold(0.5, 0.3, 0.7, gain), 0.5, 1e-12);
        XCTAssertEqualWithAccuracy(IPRSmoothThreshold(0.7, 0.3, 0.7, gain), 1.0, 1e-12);
        XCTAssertEqualWithAccuracy(IPRSmoothThreshold(0.3 + 0.25 * 0.4, 0.3, 0.7, gain), gain * 0.5, 1e-12);
        XCTAssertEqualWithAccuracy(IPRSmoothThreshold(0.3 + 0.75 * 0.4, 0.3, 0.7, gain), 1.0 - gain * 0.5, 1e-12);
        double previous = -1.0;
        for (int k = 0; k <= 32; ++k) {
            const double t = k / 32.0;
            const double forward = IPRSmoothThreshold(0.3 + t * 0.4, 0.3, 0.7, gain);
            const double mirror = IPRSmoothThreshold(0.3 + (1.0 - t) * 0.4, 0.3, 0.7, gain);
            XCTAssertGreaterThanOrEqual(forward, previous - 1e-12);
            XCTAssertEqualWithAccuracy(forward + mirror, 1.0, 1e-12);
            previous = forward;
        }
    }

    // Premultiplied half-alpha color scales the linear ramp linearly across the transition band.
    for (int k = 0; k < 7; ++k) {
        const double alpha = 32 * (k + 5) / 511.0;
        const double expected = 0.5 * fmin(fmax((alpha - 0.3) / 0.4, 0.0), 1.0);
        XCTAssertEqualWithAccuracy(0.5 * IPRSmoothThreshold(alpha, 0.3, 0.7, 0.5), expected, 1e-12);
    }
}

// MARK: - The GPU against the curve

// An 8-bit alpha ramp through several ranges and gains, read at every column.
- (void)testRampFollowsTheCurve {
    IPR_REQUIRE_METAL();
    CGImageRef image = IPRCreateAlphaRamp();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 256, 8);
    IPRLayer *layer = [IPRLayer new];
    layer.frame = root.frame;
    layer.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    [root addSublayer:layer];
    typedef struct {
        double start, end, amount;
    } IPRCase;
    const IPRCase cases[] = {{0.25, 0.75, 0.5}, {0.3, 0.7, 0.25}, {0.3, 0.7, 0.05}, {0.1, 0.9, 0.75}, {0.3, 0.7, 0}, {0.3, 0.7, 1}, {0.7, 0.3, 0.4}, {-0.5, 0.5, 0.5}, {0.4, 1.5, 0.5}, {0.5, 0.5, 0.5}};
    for (const IPRCase &c : cases) {
        layer.filters = @[ IPRSmoothFilter(c.start, c.end, c.amount, IPRColorMake(1, 1, 1, 1)) ];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        for (NSUInteger x = 0; x < 256; ++x) {
            const double expected = IPRSmoothThreshold(x / 255.0, c.start, c.end, c.amount);
            const simd_float4 actual = [out pixelAtX:x y:4];
            XCTAssertEqualWithAccuracy(actual.w, expected, 1.5 / 255, @"start %.2f end %.2f amount %.2f, alpha %lu/255", c.start, c.end, c.amount, (unsigned long)x);
            XCTAssertEqualWithAccuracy(actual.x, expected, 1.5 / 255, @"white, premultiplied");
        }
    }
    CGImageRelease(image);
}

// The texel's own alpha is used: a hard step between two texel columns stays hard, and the
// raster's edge texels are unaffected by what lies beyond.
- (void)testSamplesPerTexel {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = [IPRLayer new];
    layer.frame = CGRectMake(16, 16, 32, 32);
    const simd_float4 low = simd_make_float4(0, 0, 0, 0.25f), high = simd_make_float4(0, 0, 0, 0.75f);
    layer.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(32, 32) topLeft:low topRight:high bottomLeft:low bottomRight:high];
    layer.filters = @[ IPRSmoothFilter(0.3, 0.7, 0.5, IPRColorMake(0, 0, 1, 1)) ];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    for (NSUInteger x = 16; x < 32; ++x) {
        IPRAssertPixel(out, x, 32, IPRClear, .01f);
    }
    for (NSUInteger x = 32; x < 48; ++x) {
        IPRAssertPixel(out, x, 32, IPRBlue, .01f);
    }
    IPRAssertPixel(out, 15, 32, IPRClear, .01f);
    IPRAssertPixel(out, 48, 32, IPRClear, .01f);
}

// Every texel of the raster is mapped: a range starting below zero paints the empty margin of a
// group around its child, and a transparent color paints nothing.
- (void)testRangeBelowZeroPaintsTransparentTexels {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *parent = [IPRLayer new];
    parent.frame = CGRectMake(16, 16, 32, 32);
    [parent addSublayer:IPRSmoothSolidLayer(CGRectMake(8, 8, 16, 16), IPRRed)];
    parent.filters = @[ IPRSmoothFilter(-0.5, 0.5, 0.5, IPRColorMake(0, 1, 0, 1)) ];
    [root addSublayer:parent];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRGreen, .01f);                                  // opaque child: t = 1
                                                                                  // The parent's empty margin is outside its domain, the child's: nothing is drawn there, though alpha 0 sits at the middle of the range.
    IPRAssertPixel(out, 18, 18, IPRClear, .01f);
    IPRAssertPixel(out, 14, 14, IPRClear, .01f);                                  // outside the raster
    parent.filters = @[ IPRSmoothFilter(-0.5, 0.5, 0.5, IPRColorMake(0, 1, 0, 0)) ];
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRClear, .01f);
    IPRAssertPixel(out, 18, 18, IPRClear, .01f);
}

// MARK: - Model

- (void)testModel {
    IPRAlphaSmoothThresholdFilter *filter = [IPRAlphaSmoothThresholdFilter new];
    XCTAssertEqual(filter.start, 0.25);
    XCTAssertEqual(filter.end, 0.75);
    XCTAssertEqual(filter.amount, 0.5);
    XCTAssertTrue(IPRColorEqualToColor(filter.color, IPRColorMake(0, 0, 0, 1)));
    filter.start = -1;
    filter.end = 2;
    filter.amount = 1.5;
    filter.color = IPRColorMake(2, -1, 0.5f, 3);
    XCTAssertEqual(filter.start, -1);
    XCTAssertEqual(filter.end, 2);
    XCTAssertEqual(filter.amount, 1);
    XCTAssertTrue(IPRColorEqualToColor(filter.color, IPRColorMake(1, 0, 0.5f, 1)));
    filter.amount = -2;
    XCTAssertEqual(filter.amount, 0);
    filter.start = NAN;
    filter.end = INFINITY;
    filter.amount = NAN;
    filter.color = IPRColorMake(0, NAN, 0, 1);
    XCTAssertEqual(filter.start, -1);
    XCTAssertEqual(filter.end, 2);
    XCTAssertEqual(filter.amount, 0);
    XCTAssertTrue(IPRColorEqualToColor(filter.color, IPRColorMake(1, 0, 0.5f, 1)));
}

// A parameter change requests a frame and changes the output; an unchanged one does not.
- (void)testParameterChangeRequestsFrame {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    const float quarter = 64.f / 255.f;      // the 8-bit alpha the content stores for 0.25
    IPRLayer *layer = IPRSmoothSolidLayer(CGRectMake(24, 24, 16, 16), simd_make_float4(quarter, 0, 0, quarter));
    IPRAlphaSmoothThresholdFilter *filter = IPRSmoothFilter(0, 1, 0.5, IPRColorMake(0, 0, 1, 1));
    layer.filters = @[ filter ];
    [root addSublayer:layer];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    IPRAssertPixel(out, 32, 32, simd_make_float4(0, 0, quarter, quarter), .01f);
    NSUInteger frames = out.frameCount;
    filter.start = 0;
    filter.end = 1;
    filter.amount = 0.5;
    filter.color = IPRColorMake(0, 0, 1, 1);
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames, @"no change, no frame");
    filter.amount = 0;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 1);
    IPRAssertPixel(out, 32, 32, IPRClear, .01f);                     // alpha 0.25 lies below the middle of the range
    filter.end = 0.25;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 2);
    IPRAssertPixel(out, 32, 32, IPRBlue, .01f);
    filter.color = IPRColorMake(0, 1, 0, 1);
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 3);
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
    sdf.filters = @[ IPRSmoothFilter(0, 1, 0.5, IPRColorMake(1, 1, 1, 1)) ];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRClear, .01f);
}

// MARK: - Chains and backdrops

// After a blur the ramp maps the blurred alpha: the interior is full, the far halo is clear, and
// the output falls monotonically across the original edge.
- (void)testAppliesAfterBlur {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRSmoothSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 2;
    layer.filters = @[ blur, IPRSmoothFilter(0.2, 0.8, 0.5, IPRColorMake(0, 0, 0, 1)) ];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, simd_make_float4(0, 0, 0, 1), .01f);
    IPRAssertPixel(out, 17, 32, IPRClear, .01f);
    float previous = -1;
    for (NSUInteger x = 20; x <= 30; ++x) {
        const float value = [out pixelAtX:x y:32].w;
        XCTAssertGreaterThanOrEqual(value, previous - 0.002f, @"rises towards the interior at x %lu", (unsigned long)x);
        previous = value;
    }
    XCTAssertGreaterThan([out pixelAtX:24 y:32].w, 0.2f);
    XCTAssertLessThan([out pixelAtX:24 y:32].w, 0.8f);
}

// On a backdrop layer the ramp reads the capture beneath the window.
- (void)testBackdropCaptureIsMapped {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRSmoothSolidLayer(CGRectMake(0, 0, 32, 64), IPRGreen)];
    [root addSublayer:IPRSmoothSolidLayer(CGRectMake(32, 0, 32, 64), simd_make_float4(0, 0, 0.5f, 0.5f))];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(16, 24, 32, 16);
    backdrop.filters = @[ IPRSmoothFilter(0, 1, 0.5, IPRColorMake(1, 0, 0, 1)) ];
    [root addSublayer:backdrop];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 20, 32, IPRRed, .01f);
    IPRAssertPixel(out, 44, 32, simd_make_float4(0.5f, 0, 0.25f, 0.75f), .01f);   // half red over the translucent blue beneath
    IPRAssertPixel(out, 8, 32, IPRGreen, .01f);
}

@end
