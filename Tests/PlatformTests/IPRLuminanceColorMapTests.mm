//
//  Created by ktiays on 2026/11/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRLuminanceColorMapFilter.h"
#import "include/IPRLayerImageContent.h"
#include <cmath>
#include <simd/simd.h>
#include <vector>

@interface IPRLuminanceColorMapTests : XCTestCase
@end

@implementation IPRLuminanceColorMapTests

namespace {

static CGImageRef createInverseLumaMapImage() {
    std::vector<uint8_t> pixels(256 * 4);
    for (size_t i = 0; i < 256; ++i) {
        const uint8_t value = static_cast<uint8_t>(std::lround((1.0 - static_cast<double>(i) / 255.0) * 80.0));
        pixels[i * 4 + 0] = value;
        pixels[i * 4 + 1] = value;
        pixels[i * 4 + 2] = value;
        pixels[i * 4 + 3] = 255;
    }
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(
        pixels.data(),
        256,
        1,
        8,
        256 * 4,
        space,
        kCGBitmapByteOrder32Little | (CGBitmapInfo)kCGImageAlphaPremultipliedFirst
    );
    CGImageRef image = CGBitmapContextCreateImage(context);
    CGContextRelease(context);
    CGColorSpaceRelease(space);
    return image;
}

} // namespace

- (void)testDefaultsAndPropertyRoundTrip {
    IPRLuminanceColorMapFilter *filter = [IPRLuminanceColorMapFilter new];
    XCTAssertEqual(filter.colorMap, nullptr);
    XCTAssertEqualWithAccuracy(filter.amount, 0.0, 1e-6);
    XCTAssertEqualWithAccuracy(filter.overlayOpacity, 0.0, 1e-6);
    XCTAssertEqualWithAccuracy(filter.addWhite, 0.0, 1e-6);
    XCTAssertFalse(filter.usesAddColor);
    XCTAssertEqualWithAccuracy(filter.addColor.red, 0.0f, 1e-6f);
    XCTAssertEqualWithAccuracy(filter.addColor.green, 0.0f, 1e-6f);
    XCTAssertEqualWithAccuracy(filter.addColor.blue, 0.0f, 1e-6f);
    XCTAssertEqualWithAccuracy(filter.addColor.alpha, 1.0f, 1e-6f);

    CGImageRef map = createInverseLumaMapImage();
    filter.colorMap = map;
    XCTAssertEqual(filter.colorMap, map);
    CGImageRelease(map);

    filter.amount = 0.31;
    filter.overlayOpacity = 0.4;
    filter.addWhite = 0.37275;
    XCTAssertEqualWithAccuracy(filter.amount, 0.31, 1e-6);
    XCTAssertEqualWithAccuracy(filter.overlayOpacity, 0.4, 1e-6);
    XCTAssertEqualWithAccuracy(filter.addWhite, 0.37275, 1e-6);
    XCTAssertFalse(filter.usesAddColor);

    // Non-finite scalar values are rejected and keep prior values.
    filter.amount = NAN;
    filter.overlayOpacity = INFINITY;
    filter.addWhite = -INFINITY;
    XCTAssertEqualWithAccuracy(filter.amount, 0.31, 1e-6);
    XCTAssertEqualWithAccuracy(filter.overlayOpacity, 0.4, 1e-6);
    XCTAssertEqualWithAccuracy(filter.addWhite, 0.37275, 1e-6);

    filter.addColor = IPRColorMake(0.25f, 0.5f, 0.75f, 0.8f);
    XCTAssertTrue(filter.usesAddColor);
    XCTAssertEqualWithAccuracy(filter.addColor.red, 0.25f, 1e-6f);
    XCTAssertEqualWithAccuracy(filter.addColor.green, 0.5f, 1e-6f);
    XCTAssertEqualWithAccuracy(filter.addColor.blue, 0.75f, 1e-6f);
    XCTAssertEqualWithAccuracy(filter.addColor.alpha, 0.8f, 1e-6f);

    filter.usesAddColor = NO;
    XCTAssertFalse(filter.usesAddColor);
    XCTAssertEqualWithAccuracy(filter.addColor.red, 0.0f, 1e-6f);
    XCTAssertEqualWithAccuracy(filter.addColor.alpha, 1.0f, 1e-6f);

    filter.colorMap = nullptr;
    XCTAssertEqual(filter.colorMap, nullptr);
}

- (void)testColorMapOwnershipAndDynamicUpdate {
    IPR_REQUIRE_METAL();
    CGImageRef colorMap = createInverseLumaMapImage();
    IPRLuminanceColorMapFilter *filter = [IPRLuminanceColorMapFilter new];
    filter.colorMap = colorMap;
    filter.amount = 1.0;
    filter.addWhite = 0.0;
    CGImageRelease(colorMap);

    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 32, 32);
    IPRLayer *layer = [IPRLayer new];
    layer.frame = root.frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:simd_make_float4(0.1f, 0.1f, 0.1f, 1.0f)];
    layer.filters = @[filter];
    [root addSublayer:layer];

    IPRTestOutput *mapped = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    const simd_float4 mappedPixel = [mapped pixelAtX:16 y:16];
    XCTAssertGreaterThan(mappedPixel.x, 0.25f);
    XCTAssertEqualWithAccuracy(mappedPixel.w, 1.0f, 1e-4f);

    filter.colorMap = nullptr;
    IPRTestOutput *cleared = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(cleared, 16, 16, simd_make_float4(0.0f, 0.0f, 0.0f, 0.0f), 1e-4f);
}

- (void)testSelfOverlayBoostEnhancesContrast {
    IPR_REQUIRE_METAL();
    CGImageRef colorMap = createInverseLumaMapImage();
    IPRLuminanceColorMapFilter *filter = [IPRLuminanceColorMapFilter new];
    filter.colorMap = colorMap;
    filter.amount = 0.0;
    filter.overlayOpacity = 1.0;
    CGImageRelease(colorMap);

    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 32, 32);
    IPRLayer *dark = [IPRLayer new];
    dark.frame = CGRectMake(0, 0, 16, 32);
    dark.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 32) color:simd_make_float4(0.25f, 0.25f, 0.25f, 1.0f)];
    dark.filters = @[filter];
    [root addSublayer:dark];

    IPRLayer *light = [IPRLayer new];
    light.frame = CGRectMake(16, 0, 16, 32);
    light.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 32) color:simd_make_float4(0.75f, 0.75f, 0.75f, 1.0f)];
    light.filters = @[filter];
    [root addSublayer:light];

    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    // Self-overlay on opaque straight c = 0.25 -> 2 * 0.25^2 = 0.125; c = 0.75 -> 1 - 2 * 0.25^2 = 0.875.
    IPRAssertPixel(out, 8, 16, simd_make_float4(0.125f, 0.125f, 0.125f, 1.0f), 0.01f);
    IPRAssertPixel(out, 24, 16, simd_make_float4(0.875f, 0.875f, 0.875f, 1.0f), 0.01f);
}

@end
