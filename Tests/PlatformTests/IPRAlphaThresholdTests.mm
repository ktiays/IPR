//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <cmath>
#include <functional>

#import "PlatformTests/IPRTestSupport.h"
#include <algorithm>
#import "include/IPRAlphaThresholdFilter.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRSDFLayer.h"

/// IPRAlphaThresholdFilter: coverage rule verification, GPU evaluation on steps, corners, saddles,
/// and raster edges, color and amount bounds, invalidation, rejected inputs, chains, and backdrops.
@interface IPRAlphaThresholdTests : XCTestCase
@end

@implementation IPRAlphaThresholdTests

// MARK: - The coverage rule

/// The fraction of a pixel edge whose linearly interpolated alpha exceeds the amount.
static double IPRThresholdEdgeAbove(double p, double q, double amount) {
    const double hi = fmax(p, q), lo = fmin(p, q);
    if (hi == lo) {
        return hi > amount ? 1 : 0;
    }
    return fmin(fmax((hi - amount) / (hi - lo), 0.0), 1.0);
}

/// The coverage of a pixel from the alpha at its four corners (see IPRAlphaThresholdFilter.h).
static double IPRThresholdCoverage(double tl, double tr, double bl, double br, double amount) {
    const bool aboveTL = tl > amount, aboveTR = tr > amount, aboveBL = bl > amount, aboveBR = br > amount;
    const int count = aboveTL + aboveTR + aboveBL + aboveBR;
    if (count == 0) {
        return 0;
    }
    if (count == 4) {
        return 1;
    }
    const double top = IPRThresholdEdgeAbove(tl, tr, amount), bottom = IPRThresholdEdgeAbove(bl, br, amount);
    const double left = IPRThresholdEdgeAbove(tl, bl, amount), right = IPRThresholdEdgeAbove(tr, br, amount);
    if (count == 1) {
        if (aboveTL) {
            return 0.5 * top * left;
        }
        if (aboveTR) {
            return 0.5 * top * right;
        }
        if (aboveBL) {
            return 0.5 * left * bottom;
        }
        return 0.5 * right * bottom;
    }
    if (count == 3) {
        if (!aboveTL) {
            return 1 - 0.5 * (1 - top) * (1 - left);
        }
        if (!aboveTR) {
            return 1 - 0.5 * (1 - top) * (1 - right);
        }
        if (!aboveBL) {
            return 1 - 0.5 * (1 - left) * (1 - bottom);
        }
        return 1 - 0.5 * (1 - right) * (1 - bottom);
    }
    if (aboveTL == aboveTR) {
        return 0.5 * (left + right);
    }
    if (aboveTL == aboveBL) {
        return 0.5 * (top + bottom);
    }
    return 0.5;
}

/// The alpha of an 8-bit texel.
static double IPRQuantized8(double alpha) {
    return round(alpha * 255) / 255;
}

/// The coverage the rule gives pixel (x, y) of a texel grid whose alphas `alphaAt` reports; each
/// corner is the mean of the four texels around it.
static double IPRPixelCoverage(const std::function<double(int, int)> &alphaAt, int x, int y, double amount) {
    auto corner = [&](int cx, int cy) { return (alphaAt(cx - 1, cy - 1) + alphaAt(cx, cy - 1) + alphaAt(cx - 1, cy) + alphaAt(cx, cy)) / 4; };
    return IPRThresholdCoverage(corner(x, y), corner(x + 1, y), corner(x, y + 1), corner(x + 1, y + 1), amount);
}

static IPRLayer *IPRThresholdSolidLayer(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

static IPRAlphaThresholdFilter *IPRThresholdFilter(CGFloat amount, IPRColor color) {
    IPRAlphaThresholdFilter *filter = [IPRAlphaThresholdFilter new];
    filter.amount = amount;
    filter.color = color;
    return filter;
}

// Analytic 4-corner bilinear coverage across all marching-squares topologies (0/1/2/3/4 corners
// above, straight edges, sloped trapezoids, saddles, symmetries, and monotonicity).
- (void)testThresholdCornerCoverageCases {
    // 0 corners above / 4 corners above.
    XCTAssertEqual(IPRThresholdCoverage(0.25, 0.35, 0.30, 0.60, 0.60), 0.0);
    XCTAssertEqual(IPRThresholdCoverage(0.25, 0.35, 0.30, 0.60, 0.70), 0.0);
    XCTAssertEqual(IPRThresholdCoverage(0.25, 0.35, 0.30, 0.60, 0.24), 1.0);

    // 1 corner above: right triangle at the elevated corner.
    for (double amount : {0.26, 0.29, 0.32, 0.35, 0.37}) {
        const double leg = (0.375 - amount) / (0.375 - 0.25);
        XCTAssertEqualWithAccuracy(IPRThresholdCoverage(0.25, 0.25, 0.25, 0.375, amount), 0.5 * leg * leg, 1e-12);
    }
    for (double amount : {0.38, 0.42, 0.45, 0.50, 0.53}) {
        const double right = (0.60 - amount) / (0.60 - 0.35);
        const double bottom = (0.60 - amount) / (0.60 - 0.30);
        XCTAssertEqualWithAccuracy(IPRThresholdCoverage(0.25, 0.35, 0.30, 0.60, amount), 0.5 * right * bottom, 1e-12);
    }

    // 3 corners above (1 corner below): unit square minus the excluded corner triangle.
    for (double amount : {0.38, 0.42, 0.46, 0.49}) {
        const double leg = (amount - 0.375) / (0.5 - 0.375);
        XCTAssertEqualWithAccuracy(IPRThresholdCoverage(0.375, 0.5, 0.5, 0.75, amount), 1.0 - 0.5 * leg * leg, 1e-12);
    }
    for (double amount : {0.26, 0.28, 0.295}) {
        const double top = (amount - 0.25) / (0.55 - 0.25);
        const double left = (amount - 0.25) / (0.30 - 0.25);
        XCTAssertEqualWithAccuracy(IPRThresholdCoverage(0.25, 0.55, 0.30, 0.40, amount), 1.0 - 0.5 * top * left, 1e-12);
    }

    // 2 adjacent corners above: straight edge and sloped trapezoids, transitioning into 1-corner triangle.
    for (double amount : {0.30, 0.35, 0.40, 0.45}) {
        XCTAssertEqualWithAccuracy(IPRThresholdCoverage(0.25, 0.5, 0.25, 0.5, amount), (0.5 - amount) / 0.25, 1e-12);
    }
    for (double amount : {0.26, 0.30, 0.34, 0.37}) {
        const double left = (0.375 - amount) / (0.375 - 0.25);
        const double right = (0.5 - amount) / (0.5 - 0.25);
        XCTAssertEqualWithAccuracy(IPRThresholdCoverage(0.25, 0.25, 0.375, 0.5, amount), 0.5 * (left + right), 1e-12);
    }
    for (double amount : {0.38, 0.42, 0.46, 0.49}) {
        const double bottom = (0.5 - amount) / (0.5 - 0.375);
        const double right = (0.5 - amount) / (0.5 - 0.25);
        XCTAssertEqualWithAccuracy(IPRThresholdCoverage(0.25, 0.25, 0.375, 0.5, amount), 0.5 * bottom * right, 1e-12);
    }
    for (double amount : {0.32, 0.35, 0.38}) {
        const double top = (0.55 - amount) / (0.55 - 0.25);
        const double bottom = (0.40 - amount) / (0.40 - 0.30);
        XCTAssertEqualWithAccuracy(IPRThresholdCoverage(0.25, 0.55, 0.30, 0.40, amount), 0.5 * (top + bottom), 1e-12);
    }

    // 2 opposite corners above (saddles): exact 0.5 regardless of asymmetry or diagonal.
    for (double amount : {0.05, 0.10, 0.15, 0.20}) {
        XCTAssertEqual(IPRThresholdCoverage(0.25, 0, 0, 0.25, amount), 0.5);
        XCTAssertEqual(IPRThresholdCoverage(0, 0.25, 0.25, 0, amount), 0.5);
    }
    for (double amount : {0.11, 0.15, 0.19}) {
        XCTAssertEqual(IPRThresholdCoverage(0.25, 0.05, 0.10, 0.20, amount), 0.5);
    }
    XCTAssertEqual(IPRThresholdCoverage(0.25, 0.1, 0.15, 0.4, 0.155), 0.5);
    XCTAssertEqual(IPRThresholdCoverage(0.25, 0.1, 0.15, 0.4, 0.20), 0.5);

    // Dihedral symmetry (rotations/reflections), monotonicity, and complement duality.
    const double tl = 0.25, tr = 0.55, bl = 0.30, br = 0.40;
    double previous = 1.0;
    for (int step = 1; step < 100; ++step) {
        const double amount = step / 100.0;
        const double base = IPRThresholdCoverage(tl, tr, bl, br, amount);
        XCTAssertLessThanOrEqual(base, previous + 1e-12);
        previous = base;
        // 90-degree rotation and horizontal/vertical reflections preserve area.
        XCTAssertEqualWithAccuracy(IPRThresholdCoverage(bl, tl, br, tr, amount), base, 1e-12);
        XCTAssertEqualWithAccuracy(IPRThresholdCoverage(tr, tl, br, bl, amount), base, 1e-12);
        XCTAssertEqualWithAccuracy(IPRThresholdCoverage(bl, br, tl, tr, amount), base, 1e-12);
        // Complement duality away from exact corner equalities.
        if (fabs(amount - tl) > 1e-6 && fabs(amount - tr) > 1e-6 && fabs(amount - bl) > 1e-6 && fabs(amount - br) > 1e-6) {
            const double dual = IPRThresholdCoverage(1 - tl, 1 - tr, 1 - bl, 1 - br, 1 - amount);
            XCTAssertEqualWithAccuracy(base + dual, 1.0, 1e-12);
        }
    }
}

// MARK: - The GPU against the rule

// A vertical alpha step between two texel columns covers the two neighbouring pixels linearly.
- (void)testStepIsAntialiasedAcrossTwoPixels {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = [IPRLayer new];
    layer.frame = root.frame;
    const simd_float4 low = simd_make_float4(0, 0, 0, 0.25f), high = simd_make_float4(0, 0, 0, 0.75f);
    layer.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(64, 64) topLeft:low topRight:high bottomLeft:low bottomRight:high];
    [root addSublayer:layer];
    auto alphaAt = [](int x, int) { return IPRQuantized8(x >= 32 ? 0.75 : 0.25); };
    for (double amount : {0.28125, 0.375, 0.5625, 0.6875}) {
        layer.filters = @[ IPRThresholdFilter(amount, IPRColorMake(0, 0, 0, 1)) ];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        for (int x = 28; x <= 36; ++x) {
            const double expected = IPRPixelCoverage(alphaAt, x, 8, amount);
            const simd_float4 actual = [out pixelAtX:x y:8];
            XCTAssertEqualWithAccuracy(actual.w, expected, 1.5 / 255, @"amount %.4f, x %d", amount, x);
            XCTAssertEqual(actual.x + actual.y + actual.z, 0, @"the color is black");
        }
        XCTAssertEqualWithAccuracy([out pixelAtX:31 y:8].w, amount < 0.5 ? (0.5 - amount) / (0.5 - IPRQuantized8(0.25)) : 0, 1.5 / 255);
    }
}

// Around a right-angle corner of a step every form of the rule appears: the pixel diagonally
// outside sees one corner above, the pixels along the edges see two adjacent corners above, the
// inside pixel sees one corner below.
- (void)testCornerPixelsFollowTheRule {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = [IPRLayer new];
    layer.frame = root.frame;
    const simd_float4 low = simd_make_float4(0, 0, 0, 0.25f), high = simd_make_float4(0, 0, 0, 0.75f);
    layer.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(64, 64) topLeft:low topRight:low bottomLeft:low bottomRight:high];
    [root addSublayer:layer];
    auto alphaAt = [](int x, int y) { return IPRQuantized8(x >= 32 && y >= 32 ? 0.75 : 0.25); };
    for (double amount : {0.28125, 0.3125, 0.40625, 0.5625, 0.6875}) {
        layer.filters = @[ IPRThresholdFilter(amount, IPRColorMake(1, 1, 1, 1)) ];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        for (int y = 29; y <= 34; ++y) {
            for (int x = 29; x <= 34; ++x) {
                const double expected = IPRPixelCoverage(alphaAt, x, y, amount);
                const simd_float4 actual = [out pixelAtX:x y:y];
                XCTAssertEqualWithAccuracy(actual.w, expected, 1.5 / 255, @"amount %.4f, pixel (%d, %d)", amount, x, y);
                XCTAssertEqualWithAccuracy(actual.x, expected, 1.5 / 255, @"white, premultiplied");
            }
        }
    }
    // The values themselves, so a wrong rule and a wrong reference cannot agree by accident.
    layer.filters = @[ IPRThresholdFilter(0.3125, IPRColorMake(1, 1, 1, 1)) ];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    const double q = IPRQuantized8(0.25), Q = IPRQuantized8(0.75);
    const double corner = (3 * q + Q) / 4, edge = (q + Q) / 2;
    XCTAssertEqualWithAccuracy([out pixelAtX:31 y:31].w, 0.5 * pow((corner - 0.3125) / (corner - q), 2), 1.5 / 255, @"diagonal pixel: one corner above");
    XCTAssertEqualWithAccuracy([out pixelAtX:32 y:31].w, 0.5 * ((corner - 0.3125) / (corner - q) + (edge - 0.3125) / (edge - q)), 1.5 / 255, @"edge pixel: two adjacent above");
    XCTAssertEqualWithAccuracy([out pixelAtX:32 y:32].w, 1, 1.5 / 255, @"inside pixel: all above");
    XCTAssertEqualWithAccuracy([out pixelAtX:33 y:31].w, (edge - 0.3125) / (edge - q), 1.5 / 255, @"straight edge pixel");
}

// Two opaque squares touching at a corner: the pixel between them sees a saddle and gets one
// half, whatever the amount; its neighbours follow the rule.
- (void)testSaddleCoversOneHalf {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 32, 32);
    IPRLayer *group = [IPRLayer new];
    group.frame = root.frame;
    [group addSublayer:IPRThresholdSolidLayer(CGRectMake(8, 8, 2, 2), IPRWhite)];
    [group addSublayer:IPRThresholdSolidLayer(CGRectMake(11, 11, 2, 2), IPRWhite)];
    [root addSublayer:group];
    auto inDomain = [](int x, int y) { return x >= 8 && x < 13 && y >= 8 && y < 13; };
    auto alphaAt = [](int x, int y) {
        x = std::clamp(x, 8, 12);
        y = std::clamp(y, 8, 12);
        return ((x >= 8 && x < 10 && y >= 8 && y < 10) || (x >= 11 && x < 13 && y >= 11 && y < 13)) ? 1.0 : 0.0;
    };
    for (double amount : {0.0625, 0.125, 0.1875}) {
        group.filters = @[ IPRThresholdFilter(amount, IPRColorMake(1, 1, 1, 1)) ];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        XCTAssertEqualWithAccuracy([out pixelAtX:10 y:10].w, 0.5, 1.5 / 255, @"amount %.4f", amount);
        for (int y = 6; y <= 14; ++y) {
            for (int x = 6; x <= 14; ++x) {
                const double expected = inDomain(x, y) ? IPRPixelCoverage(alphaAt, x, y, amount) : 0;
                XCTAssertEqualWithAccuracy([out pixelAtX:x y:y].w, expected, 1.5 / 255, @"amount %.4f, pixel (%d, %d)", amount, x, y);
            }
        }
    }
}

// The corner alphas repeat the edge texels beyond the raster, so an opaque layer stays fully
// covered up to its edge; nothing is drawn beyond the input's domain, even where a zero amount's
// corner means are above zero.
- (void)testRasterEdgesAndZeroAmount {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *opaque = IPRThresholdSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
    opaque.filters = @[ IPRThresholdFilter(0.9, IPRColorMake(0, 0, 1, 1)) ];
    [root addSublayer:opaque];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    for (NSUInteger y = 24; y < 40; ++y) {
        for (NSUInteger x = 24; x < 40; ++x) {
            IPRAssertPixel(out, x, y, IPRBlue, .01f);
        }
    }
    IPRAssertPixel(out, 23, 32, IPRClear, .01f);
    IPRAssertPixel(out, 40, 32, IPRClear, .01f);

    IPRLayer *root2 = [IPRLayer new];
    root2.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *parent = [IPRLayer new];
    parent.frame = root2.frame;
    [parent addSublayer:IPRThresholdSolidLayer(CGRectMake(16, 16, 32, 32), simd_make_float4(0, 0, 0, 0.25f))];
    parent.filters = @[ IPRThresholdFilter(0, IPRColorMake(0, 1, 0, 1)) ];
    [root2 addSublayer:parent];
    out = [[IPRTestHarness harnessWithLayer:root2 renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRGreen, .01f);
    IPRAssertPixel(out, 16, 16, IPRGreen, .01f);
    // One pixel past the child its corner means are above zero, but the filter draws within its
    // input's domain, the child.
    IPRAssertPixel(out, 15, 32, IPRClear, .01f);
    IPRAssertPixel(out, 14, 32, IPRClear, .01f);
    IPRAssertPixel(out, 8, 8, IPRClear, .01f);
}

// MARK: - Color and amount

// The output is the color premultiplied by its alpha; an amount at or above one selects nothing.
- (void)testColorIsPremultipliedAndAmountBounds {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRThresholdSolidLayer(CGRectMake(16, 16, 32, 32), IPRRed);
    layer.filters = @[ IPRThresholdFilter(0.5, IPRColorMake(0, 1, 0, 0.5f)) ];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, simd_make_float4(0, 0.5f, 0, 0.5f), .01f);
    layer.filters = @[ IPRThresholdFilter(1, IPRColorMake(0, 1, 0, 1)) ];
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRClear, .01f);
    layer.filters = @[ IPRThresholdFilter(0.5, IPRColorMake(0, 1, 0, 0)) ];
    out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRClear, .01f);
}

// Defaults, clamping and rejected values.
- (void)testModel {
    IPRAlphaThresholdFilter *filter = [IPRAlphaThresholdFilter new];
    XCTAssertEqual(filter.amount, 0.5);
    XCTAssertTrue(IPRColorEqualToColor(filter.color, IPRColorMake(0, 0, 0, 1)));
    filter.amount = 0.25;
    filter.color = IPRColorMake(2, -1, 0.5f, 3);
    XCTAssertEqual(filter.amount, 0.25);
    XCTAssertTrue(IPRColorEqualToColor(filter.color, IPRColorMake(1, 0, 0.5f, 1)));
    filter.amount = NAN;
    filter.color = IPRColorMake(0, INFINITY, 0, 1);
    XCTAssertEqual(filter.amount, 0.25);
    XCTAssertTrue(IPRColorEqualToColor(filter.color, IPRColorMake(1, 0, 0.5f, 1)));
}

// An amount or color change requests a frame and changes the output; an unchanged one does not.
- (void)testParameterChangeRequestsFrame {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRThresholdSolidLayer(CGRectMake(24, 24, 16, 16), IPRHalfRedPremultiplied());
    IPRAlphaThresholdFilter *filter = IPRThresholdFilter(0.25, IPRColorMake(0, 0, 1, 1));
    layer.filters = @[ filter ];
    [root addSublayer:layer];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render];
    IPRAssertPixel(out, 32, 32, IPRBlue, .01f);
    NSUInteger frames = out.frameCount;
    filter.amount = 0.25;
    filter.color = IPRColorMake(0, 0, 1, 1);
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames, @"no change, no frame");
    filter.amount = 0.75;
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 1);
    IPRAssertPixel(out, 32, 32, IPRClear, .01f);
    filter.amount = 0.25;
    filter.color = IPRColorMake(0, 1, 0, 1);
    [h.renderer renderIfNeeded];
    XCTAssertEqual(out.frameCount, frames + 2);
    IPRAssertPixel(out, 32, 32, IPRGreen, .01f);
}

static simd_float4 IPRHalfRedPremultiplied(void) {
    return simd_make_float4(0.5f, 0, 0, 0.5f);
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
    sdf.filters = @[ IPRThresholdFilter(0.5, IPRColorMake(1, 1, 1, 1)) ];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, IPRClear, .01f);
}

// MARK: - Chains and backdrops

// After a blur the threshold cuts the blurred alpha: the shape is filled, its blurred halo
// becomes a soft edge that sits at the original silhouette, and the far halo is dropped.
- (void)testAppliesAfterBlur {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *layer = IPRThresholdSolidLayer(CGRectMake(24, 24, 16, 16), IPRRed);
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 2;
    layer.filters = @[ blur, IPRThresholdFilter(0.5, IPRColorMake(0, 0, 0, 1)) ];
    [root addSublayer:layer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 32, 32, simd_make_float4(0, 0, 0, 1), .01f);
    IPRAssertPixel(out, 18, 32, IPRClear, .01f);
    IPRAssertPixel(out, 46, 32, IPRClear, .01f);
    const float edge = [out pixelAtX:23 y:32].w + [out pixelAtX:24 y:32].w;
    XCTAssertGreaterThan(edge, 0.6f);
    XCTAssertLessThan(edge, 1.4f);
    XCTAssertGreaterThan([out pixelAtX:26 y:32].w, 0.95f);
    XCTAssertLessThan([out pixelAtX:21 y:32].w, 0.05f);
}

// On a backdrop layer the threshold reads the capture beneath the window.
- (void)testBackdropCaptureIsThresholded {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    [root addSublayer:IPRThresholdSolidLayer(CGRectMake(0, 0, 32, 64), IPRGreen)];
    [root addSublayer:IPRThresholdSolidLayer(CGRectMake(32, 0, 32, 64), simd_make_float4(0, 0, 0.25f, 0.25f))];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(16, 24, 32, 16);
    backdrop.filters = @[ IPRThresholdFilter(0.5, IPRColorMake(1, 0, 0, 1)) ];
    [root addSublayer:backdrop];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 20, 32, IPRRed, .01f);                                        // opaque green beneath: painted
    IPRAssertPixel(out, 44, 32, simd_make_float4(0, 0, 0.25f, 0.25f), .01f);          // translucent blue beneath: nothing painted
    IPRAssertPixel(out, 8, 32, IPRGreen, .01f);
    IPRAssertPixel(out, 20, 20, IPRGreen, .01f);
}

@end
