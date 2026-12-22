//
//  Created by ktiays on 2026/9/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRLayerImageContent.h"
#include <algorithm>
#include <cmath>
#include <vector>

@interface IPRImageAndCompositionTests : XCTestCase
@end

@implementation IPRImageAndCompositionTests

/// Returns the number of filled columns on row `y` starting at x = 0.
static NSUInteger IPRFilledWidth(IPRTestOutput *output, NSUInteger y) {
    NSUInteger count = 0;
    for (NSUInteger x = 0; x < output.texture.width; ++x) {
        if ([output pixelAtX:x y:y].w > 0.5f) {
            count += 1;
        } else {
            break;
        }
    }
    return count;
}

// (a) Odd sizes and non-integer scales: logical size = pixelSize / scale at every render scale.
- (void)_checkImageWidth:(size_t)pixelWidth imageScale:(CGFloat)imageScale renderScale:(CGFloat)renderScale {
    CGImageRef image = IPRCreateTestImage(pixelWidth, 20, IPRTestImageHalves);
    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 128, 32);
    IPRLayer *L = [[IPRLayer alloc] init];
    L.frame = CGRectMake(0, 0, 128, 32);
    L.contentGravity = IPRLayerContentGravityTopLeft;
    IPRLayerImageContent *content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    content.scale = imageScale;
    L.content = content;
    [root addSublayer:L];
    CGImageRelease(image);

    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:renderScale] render];
    double logicalWidth = (double)pixelWidth / imageScale;
    double expectedPixels = logicalWidth * renderScale;
    NSUInteger filled = IPRFilledWidth(output, 4);
    // A pixel is drawn when its centre is inside the quad: floor(expected - 0.5) + 1 columns.
    NSUInteger expectedColumns = (NSUInteger)ceil(expectedPixels - 0.5);
    XCTAssertEqual(filled, expectedColumns, @"width %zu scale %.2f at %.2fx", pixelWidth, imageScale, renderScale);
    // Left half red, right half blue.
    IPRAssertPixel(output, 1, 4, IPRRed, 0.05f);
    IPRAssertPixel(output, filled - 2, 4, IPRBlue, 0.05f);
}

- (void)testOddImageSizesAndScales {
    IPR_REQUIRE_METAL();
    [self _checkImageWidth:101 imageScale:2 renderScale:1];     // 50.5 pt → 50.5 px
    [self _checkImageWidth:101 imageScale:2 renderScale:1.5];   // 50.5 pt → 75.75 px
    [self _checkImageWidth:101 imageScale:2 renderScale:2];     // 50.5 pt → 101 px
    [self _checkImageWidth:33 imageScale:1.5 renderScale:1];    // 22 pt → 22 px
    [self _checkImageWidth:33 imageScale:1.5 renderScale:1.5];  // 22 pt → 33 px
}

/// A square opaque image: the top half red, the bottom half blue.
static CGImageRef IPRCreateTopRedBottomBlueImage(size_t side) {
    std::vector<uint8_t> pixels(side * side * 4);
    for (size_t y = 0; y < side; ++y) {
        for (size_t x = 0; x < side; ++x) {
            uint8_t *p = pixels.data() + (y * side + x) * 4;
            p[0] = y < side / 2 ? 255 : 0;
            p[2] = y < side / 2 ? 0 : 255;
            p[3] = 255;
        }
    }
    CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
    CGContextRef bitmap = CGBitmapContextCreate(pixels.data(), side, side, 8, side * 4, colorSpace, kCGImageAlphaPremultipliedLast);
    CGImageRef image = CGBitmapContextCreateImage(bitmap);
    CGContextRelease(bitmap);
    CGColorSpaceRelease(colorSpace);
    return image;
}

// A CGImage is drawn upright: its first row at the top,
// from the atlas at its own size and from the mipmapped texture when minified.
- (void)testImageRowsDrawTopDown {
    IPR_REQUIRE_METAL();
    for (NSNumber *side in @[@8, @256]) {
        CGImageRef image = IPRCreateTopRedBottomBlueImage(side.unsignedIntegerValue);
        IPRLayer *root = [[IPRLayer alloc] init];
        root.frame = CGRectMake(0, 0, 8, 8);
        IPRLayer *L = [[IPRLayer alloc] init];
        L.frame = CGRectMake(0, 0, 8, 8);
        L.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        [root addSublayer:L];
        CGImageRelease(image);
        IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        IPRAssertPixel(output, 4, 1, IPRRed, 0.05f);
        IPRAssertPixel(output, 4, 6, IPRBlue, 0.05f);
    }
}

/// A side x side opaque checkerboard of one-pixel squares for minification testing.
static CGImageRef IPRCreatePixelChecker(size_t side) {
    std::vector<uint8_t> pixels(side * side * 4);
    for (size_t y = 0; y < side; ++y) {
        for (size_t x = 0; x < side; ++x) {
            uint8_t *p = pixels.data() + (y * side + x) * 4;
            p[0] = p[1] = p[2] = (x + y) % 2 ? 255 : 0;
            p[3] = 255;
        }
    }
    CGColorSpaceRef colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef bitmap = CGBitmapContextCreate(pixels.data(), side, side, 8, side * 4, colorSpace, kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    CGImageRef image = CGBitmapContextCreateImage(bitmap);
    CGContextRelease(bitmap);
    CGColorSpaceRelease(colorSpace);
    return image;
}

/// The mean, standard deviation, minimum and maximum of the red channel inside a square layer
/// `side` points wide at (20, 20), drawn from `image` at 3x with `filter` for both directions.
static simd_float4 IPRFilteredStatistics(CGImageRef image, CGFloat side, IPRLayerContentFilter filter) {
    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 60, 60);
    IPRLayer *L = [[IPRLayer alloc] init];
    L.frame = CGRectMake(20, 20, side, side);
    L.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    L.minificationFilter = filter;
    L.magnificationFilter = filter;
    [root addSublayer:L];
    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:3] render];
    const NSUInteger x0 = 60 + 2, x1 = 60 + (NSUInteger)(side * 3) - 2;
    double sum = 0, squares = 0;
    float least = 1, most = 0;
    NSUInteger count = 0;
    for (NSUInteger y = x0; y < x1; ++y) {
        for (NSUInteger x = x0; x < x1; ++x) {
            const float value = [output pixelAtX:x y:y].x;
            sum += value;
            squares += value * value;
            least = std::min(least, value);
            most = std::max(most, value);
            ++count;
        }
    }
    const double mean = sum / count;
    return simd_make_float4(mean, std::sqrt(std::max(0.0, squares / count - mean * mean)), least, most);
}

// Default linear minification samples bilinearly from the full image (preserving aliasing detail:
// on this checkerboard at 96, 48, and 24 px, values span ~71..184 around 128 with std dev ~38);
// trilinear averages through a mip chain, and nearest picks single texels.
- (void)testMinificationFilterModes {
    IPR_REQUIRE_METAL();
    CGImageRef image = IPRCreatePixelChecker(256);
    for (CGFloat side : {32.0, 16.0, 8.0}) {
        const simd_float4 linear = IPRFilteredStatistics(image, side, IPRLayerContentFilterLinear);
        XCTAssertEqualWithAccuracy(linear.x, 0.5f, 0.02f, @"linear mean at %g pt", side);
        XCTAssertEqualWithAccuracy(linear.y, 38.0f / 255, 3.0f / 255, @"linear deviation at %g pt", side);
        XCTAssertEqualWithAccuracy(linear.z, 71.0f / 255, 4.0f / 255, @"linear minimum at %g pt", side);
        XCTAssertEqualWithAccuracy(linear.w, 184.0f / 255, 4.0f / 255, @"linear maximum at %g pt", side);
        const simd_float4 trilinear = IPRFilteredStatistics(image, side, IPRLayerContentFilterTrilinear);
        XCTAssertEqualWithAccuracy(trilinear.x, 0.5f, 0.02f, @"trilinear mean at %g pt", side);
        XCTAssertLessThan(trilinear.y, 0.03f, @"trilinear averages at %g pt", side);
        const simd_float4 nearest = IPRFilteredStatistics(image, side, IPRLayerContentFilterNearest);
        XCTAssertGreaterThan(nearest.y, 0.45f, @"nearest picks single texels at %g pt", side);
        XCTAssertLessThan(nearest.z, 0.01f);
        XCTAssertGreaterThan(nearest.w, 0.99f);
    }
    CGImageRelease(image);
}

// A magnified image is interpolated by default and keeps hard texel edges with a nearest filter.
- (void)testMagnificationFilterNearestKeepsTexelEdges {
    IPR_REQUIRE_METAL();
    CGImageRef image = IPRCreatePixelChecker(4);
    const simd_float4 linear = IPRFilteredStatistics(image, 32, IPRLayerContentFilterLinear);
    const simd_float4 nearest = IPRFilteredStatistics(image, 32, IPRLayerContentFilterNearest);
    CGImageRelease(image);
    XCTAssertLessThan(linear.y, 0.45f, @"linear magnification interpolates between texels");
    XCTAssertGreaterThan(nearest.y, 0.49f, @"nearest magnification keeps two values");
    XCTAssertLessThan(nearest.z, 0.01f);
    XCTAssertGreaterThan(nearest.w, 0.99f);
}

// Offscreen invariance: an identity-filtered layer at a fractional position renders identically
// to the unfiltered scene (pixel phase preserved), within color quantisation.
- (void)testIdentityFilterPreservesPixelPhase {
    IPR_REQUIRE_METAL();

    IPRTestOutput *outputs[2];
    for (int pass = 0; pass < 2; ++pass) {
        IPRLayer *root = [[IPRLayer alloc] init];
        root.frame = CGRectMake(0, 0, 64, 64);
        IPRLayer *group = [[IPRLayer alloc] init];
        group.frame = CGRectMake(10.3, 5.7, 40, 40);
        if (pass == 1) {
            group.filters = @[ [[IPRIdentityFilter alloc] init] ];
        }
        [root addSublayer:group];
        IPRLayer *child = [[IPRLayer alloc] init];
        child.frame = CGRectMake(3.4, 2.2, 30, 30);
        child.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(30, 30) topLeft:IPRRed topRight:IPRGreen bottomLeft:IPRBlue bottomRight:IPRWhite];
        [group addSublayer:child];
        outputs[pass] = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    }
    for (NSUInteger y = 0; y < 64; ++y) {
        for (NSUInteger x = 0; x < 64; ++x) {
            simd_float4 a = [outputs[0] pixelAtX:x y:y];
            simd_float4 b = [outputs[1] pixelAtX:x y:y];
            XCTAssertTrue(IPRPixelEquals(a, b, 1.0f / 255.0f), @"(%lu,%lu) differs", (unsigned long)x, (unsigned long)y);
        }
    }
}

// Presentation: repeated translucent composition against the analytic result, directly and
// through an RGBA16Unorm offscreen group.
- (void)_checkStackedTranslucencyWithGroupFilter:(BOOL)useGroup {
    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 16, 16);
    IPRLayer *group = [[IPRLayer alloc] init];
    group.frame = CGRectMake(0, 0, 16, 16);
    if (useGroup) {
        group.filters = @[ [[IPRIdentityFilter alloc] init] ];
    }
    [root addSublayer:group];
    const int count = 8;
    for (int i = 0; i < count; ++i) {
        IPRLayer *L = [[IPRLayer alloc] init];
        L.frame = CGRectMake(0, 0, 16, 16);
        L.opacity = 0.5;
        L.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 16) color:simd_make_float4(1, 0.5f, 0.25f, 1)];
        [group addSublayer:L];
    }
    IPRTestOutput *output = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    float alpha = 1.0f - powf(0.5f, count);
    simd_float4 expected = simd_make_float4(alpha, 0.5f * alpha, 0.25f * alpha, alpha);
    IPRAssertPixel(output, 8, 8, expected, 2.0f / 255.0f);
}

- (void)testStackedTranslucency {
    IPR_REQUIRE_METAL();
    [self _checkStackedTranslucencyWithGroupFilter:NO];
    [self _checkStackedTranslucencyWithGroupFilter:YES];
}

// Group opacity: a translucent layer whose subtree draws several entries is composited as a
// whole, so an opaque child never shows through the sibling above it.
- (void)testGroupOpacityCompositesOverlappingChildrenOnce {
    IPR_REQUIRE_METAL();
    for (BOOL rotated : {NO, YES}) {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
        IPRLayer *parent = [IPRLayer new]; parent.frame = CGRectMake(16, 16, 32, 32); parent.opacity = .5;
        for (auto color : {IPRRed, IPRBlue}) {
            IPRLayer *child = [IPRLayer new]; child.frame = CGRectMake(0, 0, 32, 32);
            child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:color];
            [parent addSublayer:child];
        }
        [root addSublayer:parent];
        if (rotated) parent.transform = CATransform3DMakeRotation(M_PI_2, 0, 0, 1);   // same footprint
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
        IPRAssertPixel(out, 32, 32, simd_make_float4(0, 0, .5, .5), .02f);
        IPRAssertPixel(out, 8, 8, IPRClear, .02f);
    }
}

- (void)testGroupOpacityIncludesOwnContent {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *parent = [IPRLayer new]; parent.frame = CGRectMake(0, 0, 32, 32); parent.opacity = .5;
    parent.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:IPRRed];
    IPRLayer *child = [IPRLayer new]; child.frame = CGRectMake(8, 8, 16, 16);
    child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 16) color:IPRBlue];
    [parent addSublayer:child]; [root addSublayer:parent];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 16, 16, simd_make_float4(0, 0, .5, .5), .02f);   // child over content, faded once
    IPRAssertPixel(out, 4, 4, simd_make_float4(.5, 0, 0, .5), .02f);
}

// Opacity 1 draws directly; a single-entry subtree is faded in place. Both match the group result.
- (void)testOpaqueParentAndSingleEntryMatchGroupResult {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 32, 32);
    IPRLayer *parent = [IPRLayer new]; parent.frame = root.frame;
    for (auto color : {IPRRed, IPRBlue}) {
        IPRLayer *child = [IPRLayer new]; child.frame = root.frame;
        child.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.frame.size color:color];
        [parent addSublayer:child];
    }
    [root addSublayer:parent];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRAssertPixel([h render], 16, 16, IPRBlue, .02f);
    IPRLayer *single = [IPRLayer new]; single.frame = root.frame; single.opacity = .5;
    IPRLayer *only = [IPRLayer new]; only.frame = root.frame;
    only.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.frame.size color:IPRGreen];
    [single addSublayer:only]; [root addSublayer:single];
    IPRAssertPixel([h render], 16, 16, simd_make_float4(0, .5, .5, 1), .02f);   // green at .5 over blue
}

// A layer between a bound source and its consumer keeps the per-entry fade, and the source still
// reaches the consumer in the consumer's raster space.
- (void)testSourceReferencePreservesAncestorGroupOpacity {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *host = [IPRLayer new]; host.frame = root.frame; [root addSublayer:host];
    IPRLayer *intermediate = [IPRLayer new]; intermediate.frame = root.frame; intermediate.opacity = .5; [host addSublayer:intermediate];
    IPRLayer *blue = [IPRLayer new]; blue.frame = root.frame;
    blue.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.frame.size color:IPRBlue]; [intermediate addSublayer:blue];
    IPRLayer *green = [IPRLayer new]; green.frame = CGRectMake(0, 0, 32, 32);
    green.content = [[IPRSolidColorContent alloc] initWithPixelSize:green.frame.size color:IPRGreen]; [intermediate addSublayer:green];
    IPRLayer *source = [IPRLayer new]; source.frame = CGRectMake(8, 8, 16, 16);
    source.content = [[IPRSolidColorContent alloc] initWithPixelSize:source.frame.size color:IPRRed]; [intermediate addSublayer:source];
    IPRIdentityFilter *consumer = [IPRIdentityFilter new]; consumer.sourceLayers = @[source]; host.filters = @[consumer];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 48, 48, simd_make_float4(0, 0, .5, .5), .02f);
    IPRAssertPixel(out, 16, 16, simd_make_float4(.5, 0, 0, .5), .02f);   // the complete group fades once
    IPRLayerRenderContent *result = [consumer.capturedSources objectForKey:source];
    XCTAssertNotNil(result);
    XCTAssertTrue(CGRectEqualToRect(result.frame, CGRectMake(8, 8, 16, 16)), @"%@", NSStringFromRect(result.frame));
}

@end
