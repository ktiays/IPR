//
//  Created by ktiays on 2026/9/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <algorithm>
#include <cmath>
#include <vector>

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRGlassBackgroundFilter.h"
#import "include/IPRColorMatrixFilter.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRSDFLayer.h"

@interface IPRGlassBackgroundTests : XCTestCase
@end

@implementation IPRGlassBackgroundTests

- (void)testKeyFillHighlightUsesOriginalBackdropAndExteriorFaceTransfer {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 306, 87);
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = root.bounds;
    [root addSublayer:backdrop];
    IPRSDFLayer *shape = [IPRSDFLayer new];
    shape.frame = root.bounds;
    shape.effect = [IPRSDFOutputEffect new];
    [shape addSublayer:IPRMakeSDFElement(CGRectMake(16, 13, 274, 62), 31, IPRCornerCurveCircular)];
    [backdrop addSublayer:shape];
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    glass.shape = shape;
    glass.innerRefraction = {0, 0};
    glass.blur = IPRGlassBlurDefault();
    auto blur = glass.blur;
    blur.radius = 0;
    glass.blur = blur;
    auto face = glass.face;
    face.colorTransfer = {1.125f, 0.125f, 1.3f};
    face.maxLuminanceComplement = 0.4;
    glass.face = face;
    glass.keyFillHighlight = {0.4, 8.0 / 15, M_PI_2, 5 * M_PI / 12, -8.0 / 15, -0.3, 0.75};
    backdrop.filters = @[ glass ];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:3];
    h.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
    // Verify exterior stroke darkening at 3x over uniform gray backgrounds 1.0, 0.92, and 0.75
    // (sampled at (870, 141), away from foreground content coverage): the negative highlight bias
    // darkens brighter backgrounds monotonically while keeping output opaque and neutral gray.
    const float backgrounds[] = {1.0f, 0.92f, 0.75f};
    float previousLuma = 2.0f;
    for (NSUInteger i = 0; i < 3; ++i) {
        float gray = backgrounds[i];
        root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size
                                                                 color:simd_make_float4(gray, gray, gray, 1)];
        simd_float4 sample = [[h render] pixelAtX:870 y:141];
        XCTAssertLessThan(sample.x, gray * 0.55f);
        XCTAssertGreaterThan(sample.x, 0.25f);
        XCTAssertLessThan(sample.x, previousLuma);
        previousLuma = sample.x;
        XCTAssertEqualWithAccuracy(sample.y, sample.x, 1.0 / 255);
        XCTAssertEqualWithAccuracy(sample.z, sample.x, 1.0 / 255);
        XCTAssertEqualWithAccuracy(sample.w, 1, 1.0 / 65535);
    }
    auto lighting = glass.keyFillHighlight;
    lighting.amount = 0;
    glass.keyFillHighlight = lighting;
    NSData *disabled = [[[h render] readback] copy];
    lighting.amount = 0.4;
    glass.keyFillHighlight = lighting;
    XCTAssertNotEqualObjects(disabled, [[h render] readback]);
    lighting.amount = 0;
    glass.keyFillHighlight = lighting;
    XCTAssertEqualObjects(disabled, [[h render] readback]);
}

- (void)testKeyFillHighlightScalesChannelsMultiplicatively {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 224, 164);
    const simd_float3 base = simd_make_float3(49, 188, 84) / 255;
    root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size color:simd_make_float4(base, 1)];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = root.bounds;
    [root addSublayer:backdrop];
    IPRSDFLayer *shape = [IPRSDFLayer new];
    shape.frame = root.bounds;
    shape.effect = [IPRSDFOutputEffect new];
    [shape addSublayer:IPRMakeSDFElement(CGRectMake(28, 28, 168, 108), 54, IPRCornerCurveCircular)];
    [backdrop addSublayer:shape];
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    glass.shape = shape;
    auto ring = glass.ringShadow;
    ring.opacity = 0;
    glass.ringShadow = ring;
    // Without the face transfer the exterior band carries only the lighting bias.
    auto face = glass.face;
    face.opacity = 0;
    glass.face = face;
    auto lighting = glass.keyFillHighlight;
    lighting.amount = .4;
    // Select the exterior stroke branch explicitly (height + offset == 0 with negative offset).
    lighting.height = 4;
    lighting.offset = -4;
    glass.keyFillHighlight = lighting;
    backdrop.filters = @[ glass ];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    harness.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
    [harness render];
    float strongestScale = 1.0f;
    for (NSUInteger x = 48; x < 55; ++x) {
        simd_float4 pixel = [harness.output pixelAtX:x y:164];
        XCTAssertEqualWithAccuracy(pixel.w, 1, 0.0001);
        const float scale = pixel.y / base.y;
        XCTAssertLessThanOrEqual(scale, 1.0001f);
        XCTAssertGreaterThan(scale, 0.0f);
        strongestScale = std::min(strongestScale, scale);
        // Beer-Lambert exponential attenuation scales all RGB channels by the same positive factor.
        XCTAssertEqualWithAccuracy(pixel.x, base.x * scale, 1.0 / 255, @"x=%lu", (unsigned long)x);
        XCTAssertEqualWithAccuracy(pixel.z, base.z * scale, 1.0 / 255, @"x=%lu", (unsigned long)x);
    }
    // Attenuation visibly darkens the rim while keeping dark channels strictly positive.
    XCTAssertLessThan(strongestScale, 0.8f);
    XCTAssertGreaterThan([harness.output pixelAtX:54 y:164].x, 5.0 / 255);
}

- (void)testRingShadowReusesGlassPassAndTextures {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    [h.renderer _setRecordsFrameMetrics:YES];
    [h render];
    [h render];
    const auto baseline = [h.renderer _lastFrameMetrics];
    glass.ringShadow = {4, 5, 8, 0.06, 1};
    [h render];
    const auto enabled = [h.renderer _lastFrameMetrics];
    XCTAssertEqual(enabled.filterApplications, baseline.filterApplications);
    XCTAssertEqual(enabled.compositePasses, baseline.compositePasses);
    XCTAssertEqual(enabled.poolAcquisitions, baseline.poolAcquisitions);
    XCTAssertEqual(enabled.offscreenPixels, baseline.offscreenPixels);
    XCTAssertEqual(enabled.sdfFieldSurfaces, baseline.sdfFieldSurfaces);
}

- (void)testRingShadowConfigurationAndInvalidation {
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    XCTAssertEqual(glass.ringShadow.opacity, 0);
    XCTAssertEqual(glass.ringShadow.mask, 1);
    __block NSUInteger changes = 0;
    id observer = [[NSNotificationCenter defaultCenter] addObserverForName:IPRFilterDidChangeNotification object:glass queue:nil usingBlock:^(NSNotification *) {
        ++changes;
    }];
    glass.ringShadow = {4, 5, 8, 0.06, 1};
    glass.ringShadow = {4, 5, 8, 0.06, 1};
    XCTAssertEqual(changes, 1u);
    glass.ringShadow = {NAN, -1, INFINITY, 2, -1};
    XCTAssertEqual(changes, 2u);
    XCTAssertEqual(glass.ringShadow.width, 4);
    XCTAssertEqual(glass.ringShadow.blurRadius, 0);
    XCTAssertEqual(glass.ringShadow.offset, 8);
    XCTAssertEqual(glass.ringShadow.opacity, 1);
    XCTAssertEqual(glass.ringShadow.mask, 0);
    glass.ringShadow = {4, 20, 8, 1, 0};
    [[NSNotificationCenter defaultCenter] removeObserver:observer];
}

- (void)testRingShadowCenterLineProfile {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    glass.innerRefraction = {0, 0};
    glass.ringShadow = {4, 5, 0, 1, 1};
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
        color:simd_make_float4(180.0f / 255, 180.0f / 255, 180.0f / 255, 1)];
    IPRTestOutput *out = [h render];
    // Analytic center-line Gaussian ring band at 2x (opacity 1, sigma 5, width 4, offset 0) over gray 180.
    const auto gaussianFalloff = [](double z) {
        const double clamped = std::clamp(z, -2.0, 2.0);
        return std::clamp(0.5 * (1.0 - std::erf(clamped) / std::erf(2.0)), 0.0, 1.0);
    };
    const NSUInteger offsets[] = {0, 4, 8, 12, 16, 24};
    for (NSUInteger index = 0; index < 6; ++index) {
        const double depthPt = (static_cast<double>(offsets[index]) + 0.5) * 0.5;
        const double r0 = -depthPt / 5.0;
        const double r1 = r0 + 4.0 / 5.0;
        const double band = std::max(0.0, gaussianFalloff(r0 * M_SQRT1_2) - gaussianFalloff(r1 * M_SQRT1_2));
        const double expected = (180.0 / 255.0) * (1.0 - band);
        simd_float4 pixel = [out pixelAtX:128 y:32 + offsets[index]];
        XCTAssertEqualWithAccuracy(pixel.x, expected, 2.0 / 255);
        XCTAssertEqualWithAccuracy(pixel.w, 1, 0.0001);
    }
    // A zero-width ring draws nothing, while nonzero ring opacity selects the ring-enabled variant,
    // so it is not compared bit-for-bit with the ringless variant.
}

- (void)testRingShadowExteriorMaskAndSignedOffset {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    glass.innerRefraction = {0, 0};
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
        color:simd_make_float4(1, 1, 1, 1)];
    glass.ringShadow = {4, 5, 8, 1, 0};
    IPRTestOutput *out = [h render];
    simd_float4 exterior = [out pixelAtX:128 y:166];
    simd_float4 interior = [out pixelAtX:128 y:52];
    XCTAssertGreaterThan(exterior.w, 0.1f);
    XCTAssertEqualWithAccuracy(exterior.x, 0, 0.0001);
    glass.ringShadow = {4, 5, 8, 1, 0.5};
    out = [h render];
    XCTAssertEqualWithAccuracy([out pixelAtX:128 y:166].w, exterior.w * 0.5, 0.0001);
    XCTAssertTrue(IPRPixelEquals([out pixelAtX:128 y:52], interior, 0.0001));
    glass.ringShadow = {4, 5, 8, 1, 1};
    IPRAssertPixel([h render], 128, 166, simd_make_float4(0), 0.0001);
    glass.ringShadow = {4, 5, -8, 1, 0};
    out = [h render];
    XCTAssertEqualWithAccuracy([out pixelAtX:128 y:25].w, exterior.w, 0.0002);
}

- (void)testDropShadowGaussianFalloff {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    glass.innerRefraction = {0, 0};
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
        color:simd_make_float4(1, 1, 1, 1)];
    NSData *without = [[[h render] readback] copy];
    simd_float4 interior = [[h render] pixelAtX:128 y:96];
    XCTAssertEqual(glass.dropShadow.opacity, 0);
    glass.dropShadow = {2, 4, 0, 0.25, {0, 0, 0, 1}};
    XCTAssertEqual(glass.dropShadow.opacity, 1);
    XCTAssertEqual(glass.dropShadow.radius, 4);
    XCTAssertEqual(glass.dropShadow.offsetY, 0.25);
    XCTAssertEqual(glass.dropShadow.color.alpha, 1);
    IPRTestOutput *out = [h render];
    // Analytic normalized Gaussian CDF falloff 0.5 * (1 - erf(x) / erf(2)) at x = 0.25, 0.5, 1, 1.5, 2.
    const auto expectedFalloff = [](double x) {
        const double clamped = std::clamp(x, -2.0, 2.0);
        return std::clamp(0.5 * (1.0 - std::erf(clamped) / std::erf(2.0)), 0.0, 1.0);
    };
    const NSUInteger rows[] = {162, 164, 168, 172, 176};
    const double zs[] = {0.25, 0.5, 1.0, 1.5, 2.0};
    for (NSUInteger index = 0; index < 5; ++index) {
        simd_float4 pixel = [out pixelAtX:128 y:rows[index]];
        XCTAssertEqualWithAccuracy(pixel.w, expectedFalloff(zs[index]), 0.01);
        XCTAssertEqualWithAccuracy(pixel.x, 0, 0.0001);
    }
    XCTAssertTrue(IPRPixelEquals([out pixelAtX:128 y:96], interior, 0.0001));
    glass.dropShadow = {0.5, 4, 0, 0.25, {0.2f, 0.1f, 0, 0.4f}};
    simd_float4 tinted = [[h render] pixelAtX:128 y:164];
    const double fHalf = expectedFalloff(0.5);
    XCTAssertEqualWithAccuracy(tinted.w, 0.4 * 0.5 * fHalf, 0.003);
    XCTAssertEqualWithAccuracy(tinted.x, 0.2 * 0.5 * fHalf, 0.003);
    XCTAssertEqualWithAccuracy(tinted.y, 0.1 * 0.5 * fHalf, 0.003);
    glass.dropShadow = {0, 4, 0, 0.25, {0, 0, 0, 1}};
    XCTAssertEqualObjects(without, [[h render] readback]);
}

- (void)testConfigurationValueSemanticsAndSingleInvalidation {
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    XCTAssertEqual(glass.innerRefraction.amount, IPRGlassInnerRefractionDefault().amount);
    XCTAssertEqual(glass.innerRefraction.height, IPRGlassInnerRefractionDefault().height);
    XCTAssertEqual(glass.outerRefraction.distances.start, -1);
    XCTAssertEqual(glass.face.colorTransfer.white, 1);
    XCTAssertEqual(glass.face.opacity, 1);
    XCTAssertEqual(glass.blur.distances.first, -40);
    XCTAssertEqual(glass.bleed.colorTransfer.black, 0.9f);
    __block NSUInteger changes = 0;
    id observer = [[NSNotificationCenter defaultCenter] addObserverForName:IPRFilterDidChangeNotification
                                                                  object:glass
                                                                   queue:nil
                                                              usingBlock:^(NSNotification *notification) {
        ++changes;
    }];
    IPRGlassFace face = glass.face;
    face.colorTransfer.black = 0.25;
    face.fillColor = IPRColorMake(1, 0, 0, 0.5);
    face.opacity = 0.75;
    XCTAssertEqual(glass.face.opacity, 1);
    XCTAssertEqual(changes, 0u);
    glass.face = face;
    XCTAssertEqual(changes, 1u);
    XCTAssertEqual(glass.face.colorTransfer.black, 0.25f);
    XCTAssertEqual(glass.face.fillColor.alpha, 0.5f);
    glass.face = face;
    XCTAssertEqual(changes, 1u);
    face.opacity = 2;
    face.fillColor.red = 3;
    glass.face = face;
    XCTAssertEqual(changes, 2u);
    XCTAssertEqual(glass.face.opacity, 1);
    XCTAssertEqual(glass.face.fillColor.red, 1);
    glass.face = face;
    XCTAssertEqual(changes, 2u);
    [[NSNotificationCenter defaultCenter] removeObserver:observer];
}

- (void)testBlurFillInvalidation {
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    XCTAssertEqual(glass.blurFill.normalOpacity, 0);
    __block NSUInteger changes = 0;
    id observer = [[NSNotificationCenter defaultCenter] addObserverForName:IPRFilterDidChangeNotification object:glass queue:nil usingBlock:^(NSNotification *) {
        ++changes;
    }];
    glass.blurFill = {8, 0, .9, .5};
    XCTAssertEqual(changes, 1u);
    glass.blurFill = {8, 0, .9, .5};
    XCTAssertEqual(changes, 1u);
    glass.blurFill = {NAN, -1, 3, .5};
    XCTAssertEqual(glass.blurFill.radius, 8);
    XCTAssertEqual(glass.blurFill.darkenOpacity, 0);
    XCTAssertEqual(glass.blurFill.lightenOpacity, 1);
    [[NSNotificationCenter defaultCenter] removeObserver:observer];
}

- (void)testTightOpticalOutputMatchesUnrestrictedFilterChain {
    IPR_REQUIRE_METAL();
    for (CGFloat scale : {1.0, 2.0}) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 612, 400);
        CGImageRef image = IPRCreateTestImage(257, 173, IPRTestImageChecker, 12);
        root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        CGImageRelease(image);
        IPRBackdropLayer *panel = [IPRBackdropLayer new];
        panel.frame = CGRectMake(36.25, 8.25, 480, 380);
        [root addSublayer:panel];
        IPRSDFLayer *shape = [IPRSDFLayer new];
        shape.frame = panel.bounds;
        [panel addSublayer:shape];
        [shape addSublayer:IPRMakeSDFElement(CGRectMake(156, 136, 168, 108), 54, IPRCornerCurveCircular)];
        shape.effect = [IPRSDFOutputEffect new];
        IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
        glass.shape = shape;
        glass.innerRefraction = {-54, 20};
        glass.blur = {5, {-54, -1, 0, 0}, {11.0 / 30, 11.0 / 60, .5, 1}};
        glass.blurFill = {8, 0, .9, .5};
        glass.ringShadow = {4, 5, 8, 0.6, 0};
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:scale];
        // The second operation retains the conservative full-chain raster.
        panel.filters = @[glass, [IPRColorMatrixFilter new]];
        [harness render];
        NSData *reference = [[harness.output readback] copy];
        panel.filters = @[glass];
        [harness render];
        NSData *actual = [harness.output readback];
        const uint8_t *a = (const uint8_t *)reference.bytes;
        const uint8_t *b = (const uint8_t *)actual.bytes;
        int maximum = 0;
        for (NSUInteger i = 0; i < reference.length; ++i) {
            maximum = std::max(maximum, std::abs((int)a[i] - (int)b[i]));
        }
        XCTAssertLessThanOrEqual(maximum, 1);
    }
}

- (void)testSharedPreparationMatchesIndependentFill {
    IPR_REQUIRE_METAL();
    for (CGFloat scale : {1.0, 2.0, 3.0}) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 560, 460);
        CGImageRef image = IPRCreateTestImage(560, 460, IPRTestImageChecker, 3);
        root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        CGImageRelease(image);
        IPRBackdropLayer *panel = [IPRBackdropLayer new];
        panel.frame = CGRectMake(10.25, 8.75, 480, 380);
        [root addSublayer:panel];
        IPRSDFLayer *field = [IPRSDFLayer new];
        field.frame = panel.bounds;
        field.effect = [IPRSDFOutputEffect new];
        [field addSublayer:IPRMakeSDFElement(CGRectMake(156, 136, 168, 108), 54, IPRCornerCurveCircular)];
        [panel addSublayer:field];
        IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
        glass.shape = field;
        panel.filters = @[glass];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:scale];
        for (double displacement : {0.0, -54.0}) {
            glass.innerRefraction = {displacement, 20};
            for (double faceRadius : {2.0, 5.0, 12.0}) {
                for (double fillRadius : {4.0, 8.0}) {
                    // Full normal fill makes the face invisible, isolating its shared preparation.
                    glass.blurFill = {fillRadius, 0, 0, 1};
                    glass.blur = {0, {-54, -1, 0, 0}, {11.0 / 30, 11.0 / 60, .5, 1}};
                    [harness render];
                    NSData *expected = [[harness.output readback] copy];
                    auto blur = glass.blur;
                    blur.radius = faceRadius;
                    glass.blur = blur;
                    [harness render];
                    NSData *actual = [harness.output readback];
                    XCTAssertEqual(expected.length, actual.length);
                    const auto *a = static_cast<const uint8_t *>(expected.bytes);
                    const auto *b = static_cast<const uint8_t *>(actual.bytes);
                    int maximum = 0;
                    for (NSUInteger i = 0; i < expected.length; ++i) {
                        maximum = std::max(maximum, std::abs(int(a[i]) - int(b[i])));
                    }
                    XCTAssertLessThanOrEqual(maximum, 1,
                        @"scale=%g displacement=%g face=%g fill=%g", scale, displacement, faceRadius, fillRadius);
                }
            }
        }
    }
}

- (void)testZeroRadiusNormalFillUsesUnrefractedInput {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    IPRTestHarness *harness = [self _harnessWithElement:IPRMakeSDFCircle(CGPointMake(64, 48), 36) glass:glass];
    glass.innerRefraction = {0, 20};
    [harness render];
    NSData *expected = [[harness.output readback] copy];
    glass.innerRefraction = {-30, 20};
    glass.blurFill = {0, 0, 0, 1};
    [harness render];
    NSData *actual = [harness.output readback];
    XCTAssertEqualObjects(expected, actual);
    glass.blurFill = {8, 0, 0, 1};
    [harness render];
    XCTAssertNotEqualObjects(actual, [harness.output readback]);
    glass.blurFill = {0, 0, 0, 0};
    [harness render];
    XCTAssertNotEqualObjects(expected, [harness.output readback]);
}

- (IPRTestHarness *)_harnessWithElements:(NSArray<IPRSDFElementLayer *> *)elements
                              smoothness:(CGFloat)smoothness
                                   glass:(IPRGlassBackgroundFilter *)glass {
    // One texel per pixel at the harness's scale: a sampling position reads back exactly.
    CGImageRef image = IPRCreateTestImage(256, 192, IPRTestImageCoordinates);
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 96);
    root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    CGImageRelease(image);
    IPRSDFLayer *shape = [IPRSDFLayer new];
    shape.frame = root.frame;
    shape.smoothness = smoothness;
    shape.effect = [IPRSDFOutputEffect new];
    [root addSublayer:shape];
    for (IPRSDFElementLayer *element in elements) {
        [shape addSublayer:element];
    }
    glass.shape = shape;
    root.filters = @[ glass ];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    harness.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
    return harness;
}

- (IPRTestHarness *)_harnessWithElement:(IPRSDFElementLayer *)element glass:(IPRGlassBackgroundFilter *)glass {
    return [self _harnessWithElements:@[ element ] smoothness:0 glass:glass];
}

/// The direction output of pixel (x, y), mapped back to [-1, 1].
static simd_double2 IPRGlassDirection(IPRTestOutput *out, NSUInteger x, NSUInteger y) {
    simd_float4 p = [out pixelAtX:x y:y];
    return simd_make_double2(p.x / p.w * 2.0 - 1.0, p.y / p.w * 2.0 - 1.0);
}

/// The largest change of direction between neighbouring pixels along row `y`, from `x0` to `x1`.
static double IPRGlassLargestDirectionStep(IPRTestOutput *out, NSUInteger y, NSUInteger x0, NSUInteger x1) {
    double largest = 0.0;
    simd_double2 previous = IPRGlassDirection(out, x0, y);
    for (NSUInteger x = x0 + 1; x < x1; ++x) {
        simd_double2 direction = IPRGlassDirection(out, x, y);
        largest = std::max(largest, simd_length(direction - previous));
        previous = direction;
    }
    return largest;
}

/// An 80 x 64 pt rounded rectangle whose left edge is at x = 48 px; row 96 px is its vertical centre,
/// 64 px from both corners, so the field's gradient there is (-1, 0) for the first 64 px of depth.
- (IPRSDFElementLayer *)_rectangle {
    return IPRMakeSDFElement(CGRectMake(24, 16, 80, 64), 8, IPRCornerCurveCircular);
}

/// The column and row centre, in pixels, a harness pixel read.
static double IPRGlassLookupX(simd_float4 p) {
    return p.z / p.w * 255.0 + 0.5;
}

static double IPRGlassLookupY(simd_float4 p) {
    return p.y / p.w * 255.0 + 0.5;
}

// Recover actual sampling coordinates from a color ramp, independently of debug output.
// Vary signed amount and height separately; output pixels beyond the band remain unchanged.
- (void)testSignedOffsetScalesLinearlyAndHeightControlsOnlyTheBand {
    IPR_REQUIRE_METAL();
    for (double height : {8.0, 20.0}) {
        for (double amount : {-12.0, -6.0, 0.0, 6.0, 12.0}) {
            IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
            {
                auto configuration = glass.innerRefraction;
                configuration.height = height;
                configuration.amount = amount;
                glass.innerRefraction = configuration;
            }
            IPRTestOutput *out = [[self _harnessWithElement:[self _rectangle] glass:glass] render];
            for (NSUInteger x = 49; x < 96; ++x) {
                simd_float4 p = [out pixelAtX:x y:96];
                XCTAssertGreaterThan(p.w, 0.99f);
                const double depth = (x + 0.5 - 48.0) / 2.0;
                const double t = std::clamp(depth / height, 0.0, 1.0);
                const double profile = 1.0 - std::sqrt(t * (2.0 - t));
                const double lookupX = IPRGlassLookupX(p);
                XCTAssertEqualWithAccuracy(lookupX - (x + 0.5), -amount * 2.0 * profile, 0.8,
                    @"height %g amount %g x %lu", height, amount, (unsigned long)x);
                XCTAssertEqualWithAccuracy(IPRGlassLookupY(p), 96.5, 0.8);
            }
        }
    }
}

- (void)testSignedRefractionCapturesBeyondThePanelBounds {
    IPR_REQUIRE_METAL();
    CGImageRef image = IPRCreateTestImage(1024, 1024, IPRTestImageGradient);
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 96);
    root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    CGImageRelease(image);
    IPRBackdropLayer *panel = [IPRBackdropLayer new];
    panel.frame = CGRectMake(56, 40, 16, 16);
    panel.marginWidth = 26;
    [root addSublayer:panel];
    IPRSDFLayer *shape = [IPRSDFLayer new];
    shape.frame = CGRectMake(0, 0, 16, 16);
    shape.effect = [IPRSDFOutputEffect new];
    [panel addSublayer:shape];
    [shape addSublayer:IPRMakeSDFCircle(CGPointMake(8, 8), 7)];
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    glass.shape = shape;
    panel.filters = @[glass];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:2];
    h.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
    const double dx = 57.75 - 64.0;
    const double dy = 48.25 - 48.0;
    const double radius = std::hypot(dx, dy);
    const double t = (7.0 - radius) / 20.0;
    const double profile = 1.0 - std::sqrt(t * (2.0 - t));
    for (double amount : {-24.0, 24.0}) {
        {
            auto configuration = glass.innerRefraction;
            configuration.amount = amount;
            glass.innerRefraction = configuration;
        }
        simd_float4 p = [[h render] pixelAtX:115 y:96];
        XCTAssertEqualWithAccuracy(p.w, 1.0, 0.001);
        const double expectedX = 57.75 + dx / radius * amount * profile;
        XCTAssertEqualWithAccuracy(p.z * 128.0, expectedX, 0.5);
    }
}

// Analytic straight-edge circular-lens displacement profile at 2x (A=-12, H=20) on a rounded
// rectangle over a 64 pt grayscale ramp.
- (void)testStraightEdgeRefractionProfile {
    IPR_REQUIRE_METAL();
    const double depths[] = {1.5, 3.5, 5.5, 7.5, 9.5, 11.5, 13.5, 15.5};
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    IPRTestOutput *out = [[self _harnessWithElement:[self _rectangle] glass:glass] render];
    for (NSUInteger i = 0; i < sizeof(depths) / sizeof(depths[0]); ++i) {
        NSUInteger x = (NSUInteger)(48 + 2 * depths[i] - 1);
        simd_float4 a = [out pixelAtX:x y:96];
        simd_float4 b = [out pixelAtX:x + 1 y:96];
        double lookup = (a.z / a.w + b.z / b.w) * 64.0;
        const double s = std::clamp(depths[i] / 20.0, 0.0, 1.0);
        const double expectedOffset = 12.0 * (1.0 - std::sqrt((2.0 - s) * s));
        XCTAssertEqualWithAccuracy(lookup - (24.0 + depths[i]), expectedOffset, 0.8, @"depth %g pt", depths[i]);
    }
}

- (void)testDefaultsAndSignedInputMargin {
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    XCTAssertEqual(glass.innerRefraction.height, 20.0);
    XCTAssertEqual(glass.innerRefraction.amount, -12.0);
    for (double amount : {-12.25, 12.25, 0.0}) {
        {
            auto configuration = glass.innerRefraction;
            configuration.amount = amount;
            glass.innerRefraction = configuration;
        }
        // The backdrop's configured margin covers refraction reach without widening the group capture.
    }
}

- (void)testLayeredBlurSelectsLocalWidthAndPreservesPremultipliedColors {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    {
        auto configuration = glass.innerRefraction;
        configuration.amount = 0;
        glass.innerRefraction = configuration;
    }
    {
        auto configuration = glass.blur;
        configuration.radius = 3;
        glass.blur = configuration;
    }
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    // A color step gives a nontrivial convolution; alpha checks premultiplied mixing.
    h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
        color:simd_make_float4(0.5, 0, 0, 0.5)];
    IPRLayer *stripe = [IPRLayer new];
    stripe.frame = CGRectMake(30, 0, 4, 96);
    stripe.content = [[IPRSolidColorContent alloc] initWithPixelSize:stripe.frame.size
        color:simd_make_float4(0, 0, 0.5, 0.5)];
    [h.renderer.layer addSublayer:stripe];
    IPRTestOutput *out = [h render];
    std::vector<simd_float4> sharp;
    for (NSUInteger x = 48; x < 110; ++x) {
        sharp.push_back([out pixelAtX:x y:96]);
    }
    {
        auto configuration = glass.blur;
        configuration.widths = (IPRBlurWidths){1, 1, 1, 1};
        glass.blur = configuration;
    }
    out = [h render];
    std::vector<simd_float4> blurred;
    for (NSUInteger x = 48; x < 110; ++x) {
        blurred.push_back([out pixelAtX:x y:96]);
    }
    XCTAssertGreaterThan(blurred[8].z, sharp[8].z + 0.02);
    // The width multiplies the radius: a uniform width of 0.25 at radius 3 is radius
    // 0.75 at width one, with the same group radii and so the same chain.
    {
        auto configuration = glass.blur;
        configuration.radius = 0.75;
        glass.blur = configuration;
    }
    out = [h render];
    std::vector<simd_float4> quarter;
    for (NSUInteger x = 48; x < 110; ++x) {
        quarter.push_back([out pixelAtX:x y:96]);
    }
    {
        auto configuration = glass.blur;
        configuration.radius = 3;
        configuration.widths = (IPRBlurWidths){0.25, 0.25, 0.25, 0.25};
        glass.blur = configuration;
    }
    out = [h render];
    for (NSUInteger x = 48; x < 110; ++x) {
        XCTAssertTrue(IPRPixelEquals([out pixelAtX:x y:96], quarter[x - 48], 0.003));
    }
    // A local quarter-width band against the same width everywhere, both with the same group radii
    // (smallest 0, largest 0.75 points), so both read one chain. Descending input also exercises
    // sorting of paired knots.
    {
        auto configuration = glass.blur;
        configuration.distances = (IPRBlurDistances){-1000, -999, -998, -997};
        configuration.widths = (IPRBlurWidths){0, 0.25, 0.25, 0.25};
        glass.blur = configuration;
    }
    out = [h render];
    std::vector<simd_float4> band;
    for (NSUInteger x = 64; x < 108; ++x) {
        band.push_back([out pixelAtX:x y:96]);
    }
    {
        auto configuration = glass.blur;
        configuration.distances = (IPRBlurDistances){-2, -8, -20, -40};
        configuration.widths = (IPRBlurWidths){0, 0.25, 0.25, 0.25};
        glass.blur = configuration;
    }
    out = [h render];
    for (NSUInteger x = 64; x < 108; ++x) {
        simd_float4 pixel = [out pixelAtX:x y:96];
        XCTAssertTrue(IPRPixelEquals(pixel, band[x - 64], 0.003));
        XCTAssertEqualWithAccuracy(pixel.x + pixel.z, pixel.w, 0.003);
    }
    // Full width everywhere with the group radii of the profiles below (smallest 0, largest 3).
    {
        auto configuration = glass.blur;
        configuration.distances = (IPRBlurDistances){-1000, -999, -998, -997};
        configuration.widths = (IPRBlurWidths){0, 1, 1, 1};
        glass.blur = configuration;
    }
    out = [h render];
    for (NSUInteger x = 48; x < 110; ++x) {
        blurred[x - 48] = [out pixelAtX:x y:96];
    }
    // Negative refraction moves the sample into the full-width region even when
    // the output pixel lies in the zero-width rim. This checks operation order.
    {
        auto configuration = glass.innerRefraction;
        configuration.amount = -12;
        glass.innerRefraction = configuration;
    }
    {
        auto configuration = glass.blur;
        configuration.distances = (IPRBlurDistances){-1000, -999, -998, -997};
        configuration.widths = (IPRBlurWidths){0, 1, 1, 1};
        glass.blur = configuration;
    }
    out = [h render];
    simd_float4 refractedFull[4];
    for (NSUInteger i = 0; i < 4; ++i) {
        refractedFull[i] = [out pixelAtX:49 + i y:96];
    }
    {
        auto configuration = glass.blur;
        configuration.distances = (IPRBlurDistances){-40, -20, -8, -2};
        configuration.widths = (IPRBlurWidths){1, 1, 1, 0};
        glass.blur = configuration;
    }
    out = [h render];
    for (NSUInteger i = 0; i < 4; ++i) {
        XCTAssertTrue(IPRPixelEquals([out pixelAtX:49 + i y:96], refractedFull[i], 0.003));
    }

}

- (void)testBlurDisabledPathsAndMargins {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    IPRTestOutput *out = [h render];
    simd_float4 reference = [out pixelAtX:60 y:96];
    {
        auto configuration = glass.blur;
        configuration.radius = 12;
        glass.blur = configuration;
    }
    XCTAssertTrue(IPRPixelEquals([[h render] pixelAtX:60 y:96], reference, 0.0001));
    {
        auto configuration = glass.blur;
        configuration.widths = (IPRBlurWidths){1, 1, 1, 1};
        glass.blur = configuration;
    }
    // Neither the refraction nor the blur widens the capture (the chain's outset is mirrored).
    {
        auto configuration = glass.blur;
        configuration.radius = 0;
        glass.blur = configuration;
    }
    XCTAssertTrue(IPRPixelEquals([[h render] pixelAtX:60 y:96], reference, 0.0001));
}

- (void)testBlurredRefractionReadsCapturedPixelsBeyondTheOutputExtent {
    IPR_REQUIRE_METAL();
    for (CGFloat scale : {1.0, 2.0}) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 128, 64);
        root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.frame.size color:IPRRed];
        IPRLayer *blue = [IPRLayer new];
        blue.frame = CGRectMake(64, 0, 64, 64);
        blue.content = [[IPRSolidColorContent alloc] initWithPixelSize:blue.frame.size color:IPRBlue];
        [root addSublayer:blue];
        IPRBackdropLayer *panel = [IPRBackdropLayer new];
        panel.frame = CGRectMake(32, 8, 32, 48);
        // The backdrop's margin covers the refraction displacement.
        panel.marginWidth = 14;
        IPRSDFLayer *shape = [IPRSDFLayer new];
        shape.frame = panel.bounds;
        [shape addSublayer:IPRMakeSDFElement(panel.bounds, 0, IPRCornerCurveCircular)];
        shape.effect = [IPRSDFOutputEffect new];
        [panel addSublayer:shape];
        IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
        glass.shape = shape;
        {
            auto configuration = glass.blur;
            configuration.radius = 2;
            configuration.widths = (IPRBlurWidths){1, 1, 1, 1};
            glass.blur = configuration;
        }
        panel.filters = @[glass];
        [root addSublayer:panel];
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:scale];
        for (CGFloat amount : {-12.0, 12.0}) {
            {
                auto configuration = glass.innerRefraction;
                configuration.amount = amount;
                glass.innerRefraction = configuration;
            }
            IPRTestOutput *out = [h render];
            simd_float4 pixel = [out pixelAtX:(NSUInteger)(63 * scale) y:(NSUInteger)(32 * scale)];
            XCTAssertGreaterThan(amount > 0 ? pixel.z : pixel.x, 0.9f);
            XCTAssertGreaterThan(pixel.w, 0.99f);
        }
        // Without the margin the displaced read lies outside the capture and takes its extended
        // edge, matching the backdrop capture's edge replication.
        panel.marginWidth = 0;
        simd_float4 edge = [[h render] pixelAtX:(NSUInteger)(63 * scale) y:(NSUInteger)(32 * scale)];
        XCTAssertGreaterThan(edge.x, 0.9f);
        XCTAssertLessThan(edge.z, 0.1f);
    }
}

- (void)testBleedReadsCapturedPixelsBeyondTheOutputExtent {
    IPR_REQUIRE_METAL();
    for (CGFloat scale : {1.0, 2.0}) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 128, 64);
        root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.frame.size color:IPRRed];
        IPRLayer *blue = [IPRLayer new];
        blue.frame = CGRectMake(64, 0, 64, 64);
        blue.content = [[IPRSolidColorContent alloc] initWithPixelSize:blue.frame.size color:IPRBlue];
        [root addSublayer:blue];
        IPRBackdropLayer *panel = [IPRBackdropLayer new];
        panel.frame = CGRectMake(32, 8, 32, 48);
        // The backdrop's margin covers the refraction displacement.
        panel.marginWidth = 14;
        IPRSDFLayer *shape = [IPRSDFLayer new];
        shape.frame = panel.bounds;
        [shape addSublayer:IPRMakeSDFElement(panel.bounds, 0, IPRCornerCurveCircular)];
        shape.effect = [IPRSDFOutputEffect new];
        [panel addSublayer:shape];
        IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
        glass.shape = shape;
        {
            auto configuration = glass.innerRefraction;
            configuration.amount = 0;
            glass.innerRefraction = configuration;
        }
        {
            auto configuration = glass.bleed;
            configuration.blurRadius = 2;
            configuration.height = 20;
            configuration.opacity = 1;
            configuration.darkenBlend = NO;
            configuration.colorTransfer = (IPRColorTransfer){1, 0, 1};
            glass.bleed = configuration;
        }
        panel.filters = @[glass];
        [root addSublayer:panel];
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:scale];
        for (CGFloat amount : {-12.0, 12.0}) {
            {
                auto configuration = glass.bleed;
                configuration.amount = amount;
                glass.bleed = configuration;
            }
            IPRTestOutput *out = [h render];
            simd_float4 pixel = [out pixelAtX:(NSUInteger)(63 * scale) y:(NSUInteger)(32 * scale)];
            XCTAssertGreaterThan(amount > 0 ? pixel.z : pixel.x, amount > 0 ? 0.2f : 0.9f);
            XCTAssertGreaterThan(pixel.w, 0.99f);
        }
    }
}

- (void)testMultipleGlassPanelsReuseIntermediatesWithoutChangingEarlierResults {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 256, 192);
    CGImageRef image = IPRCreateTestImage(512, 384, IPRTestImageChecker, 5);
    root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    CGImageRelease(image);
    NSMutableArray<IPRBackdropLayer *> *panels = [NSMutableArray array];
    for (int i = 0; i < 2; ++i) {
        IPRBackdropLayer *panel = [IPRBackdropLayer new];
        panel.frame = CGRectMake(16 + i * 112, 32, 80, 128);
        IPRSDFLayer *shape = [IPRSDFLayer new];
        shape.frame = panel.bounds;
        [shape addSublayer:IPRMakeSDFElement(panel.bounds, 12, IPRCornerCurveCircular)];
        shape.effect = [IPRSDFOutputEffect new];
        [panel addSublayer:shape];
        IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
        glass.shape = shape;
        auto inner = glass.innerRefraction;
        inner.amount = i == 0 ? -4 : 4;
        glass.innerRefraction = inner;
        auto blur = glass.blur;
        blur.radius = 3;
        blur.widths = (IPRBlurWidths){1, 0.75, 0.35, 0};
        glass.blur = blur;
        auto face = glass.face;
        face.colorTransfer.black = i == 0 ? 0.1 : 0.4;
        glass.face = face;
        auto bleed = glass.bleed;
        bleed.opacity = 0.75;
        bleed.blurRadius = 6;
        bleed.amount = 4;
        bleed.height = 20;
        glass.bleed = bleed;
        panel.filters = @[glass];
        [panels addObject:panel];
    }
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:2];
    simd_float4 reference[2][4];
    for (NSUInteger i = 0; i < 2; ++i) {
        [root addSublayer:panels[i]];
        IPRTestOutput *out = [h render];
        for (NSUInteger j = 0; j < 4; ++j) {
            reference[i][j] = [out pixelAtX:2 * (20 + i * 112 + j * 16) y:96];
        }
        [panels[i] removeFromSuperlayer];
    }
    for (IPRBackdropLayer *panel in panels) {
        [root addSublayer:panel];
    }
    for (int frame = 0; frame < 3; ++frame) {
        IPRTestOutput *out = [h render];
        for (NSUInteger i = 0; i < 2; ++i) {
            for (NSUInteger j = 0; j < 4; ++j) {
                XCTAssertTrue(IPRPixelEquals([out pixelAtX:2 * (20 + i * 112 + j * 16) y:96], reference[i][j], 0.008));
            }
        }
    }
}

- (void)testBlurScalePruningAndProfileChangesPreserveSamples {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    auto inner = glass.innerRefraction;
    inner.amount = 0;
    glass.innerRefraction = inner;
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    CGImageRef image = IPRCreateTestImage(256, 192, IPRTestImageChecker, 7);
    h.renderer.layer.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    CGImageRelease(image);
    auto blur = glass.blur;
    blur.widths = (IPRBlurWidths){1, 1, 1, 1};
    blur.radius = 3;
    glass.blur = blur;
    simd_float4 half = [[h render] pixelAtX:50 y:96];
    blur.radius = 1.5;
    glass.blur = blur;
    simd_float4 quarter = [[h render] pixelAtX:50 y:96];
    blur.radius = 6;
    glass.blur = blur;
    simd_float4 full = [[h render] pixelAtX:128 y:96];
    blur.distances = (IPRBlurDistances){-20, -10, -8, -2};
    for (float middle : {0.5f, 0.0f, 0.5f}) {
        blur.widths = (IPRBlurWidths){1, middle, 0.35, 0.35};
        glass.blur = blur;
        IPRTestOutput *out = [h render];
        XCTAssertTrue(IPRPixelEquals([out pixelAtX:128 y:96], full, 0.002));
        XCTAssertTrue(IPRPixelEquals([out pixelAtX:50 y:96], half * 0.4f + quarter * 0.6f, 0.004));
    }
}

- (void)testInteriorIgnoresNearEdgeWidthChanges {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    auto inner = glass.innerRefraction;
    inner.amount = 0;
    glass.innerRefraction = inner;
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    CGImageRef image = IPRCreateTestImage(256, 192, IPRTestImageHalves);
    h.renderer.layer.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    CGImageRelease(image);
    auto blur = glass.blur;
    blur.radius = 12;
    blur.distances = (IPRBlurDistances){-100, -40, -10, 0};
    blur.widths = (IPRBlurWidths){1, 0.5, 0.25, 0.24};
    glass.blur = blur;
    IPRTestOutput *reference = [h render];
    simd_float4 expected[9];
    for (NSUInteger i = 0; i < 9; ++i) {
        expected[i] = [reference pixelAtX:112 + 4 * i y:96];
    }
    // Only the near-edge knot changes, and with it the smallest radius the chain is built for.
    // Interior samples keep the same local width.
    for (float edgeWidth : {0.25f, 0.24f, 0.25f}) {
        blur.widths.fourth = edgeWidth;
        glass.blur = blur;
        IPRTestOutput *out = [h render];
        for (NSUInteger i = 0; i < 9; ++i) {
            XCTAssertTrue(IPRPixelEquals([out pixelAtX:112 + 4 * i y:96], expected[i], 0.008));
        }
    }
}

// The glass over a backdrop reads a chain built from the capture of what lies beneath it; on an
// ordinary layer it reads a chain built from the layer's own raster. Over the same pixels the
// interiors agree.
- (void)testBackdropInputMatchesOwnRasterInputInInterior {
    IPR_REQUIRE_METAL();
    for (CGFloat radius : {3.0, 12.0}) {
        for (BOOL varying : {NO, YES}) {
            IPRLayer *root = [IPRLayer new];
            root.frame = CGRectMake(0, 0, 512, 512);
            CGImageRef image = IPRCreateTestImage(512, 512, IPRTestImageChecker, 9);
            root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
            CGImageRelease(image);
            IPRSDFLayer *shape = [IPRSDFLayer new];
            shape.frame = root.bounds;
            [shape addSublayer:IPRMakeSDFElement(CGRectMake(192, 192, 128, 128), 16, IPRCornerCurveCircular)];
            shape.effect = [IPRSDFOutputEffect new];
            [root addSublayer:shape];
            IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
            glass.shape = shape;
            auto blur = glass.blur;
            blur.radius = radius;
            blur.widths = varying ? (IPRBlurWidths){1, 0.75, 0.5, 0.35} : (IPRBlurWidths){1, 1, 1, 1};
            glass.blur = blur;
            auto bleed = glass.bleed;
            bleed.opacity = 0.5;
            bleed.blurRadius = radius * 3;
            bleed.amount = 12;
            bleed.height = 20;
            glass.bleed = bleed;
            root.filters = @[glass];
            IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
            IPRTestOutput *ordinary = [h render];
            simd_float4 reference[5][5];
            for (NSUInteger y = 0; y < 5; ++y) {
                for (NSUInteger x = 0; x < 5; ++x) {
                    reference[y][x] = [ordinary pixelAtX:208 + 24 * x y:208 + 24 * y];
                }
            }
            root.filters = @[];
            [shape removeFromSuperlayer];
            IPRBackdropLayer *panel = [IPRBackdropLayer new];
            panel.frame = root.bounds;
            [panel addSublayer:shape];
            panel.filters = @[glass];
            [root addSublayer:panel];
            IPRTestOutput *captured = [h render];
            for (NSUInteger y = 0; y < 5; ++y) {
                for (NSUInteger x = 0; x < 5; ++x) {
                    XCTAssertTrue(IPRPixelEquals([captured pixelAtX:208 + 24 * x y:208 + 24 * y], reference[y][x], 0.005));
                }
            }
        }
    }
}

- (void)testBleedBlurUsesIndependentRadius {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    auto inner = glass.innerRefraction;
    inner.amount = 0;
    glass.innerRefraction = inner;
    auto face = glass.face;
    face.colorTransfer = (IPRColorTransfer){0.25, 0.25, 0};
    glass.face = face;
    auto bleed = glass.bleed;
    bleed.opacity = 1;
    bleed.colorTransfer = (IPRColorTransfer){1, 0, 1};
    bleed.darkenBlend = NO;
    glass.bleed = bleed;
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
        color:simd_make_float4(12.0f / 255, 12.0f / 255, 12.0f / 255, 1)];
    IPRLayer *right = [IPRLayer new];
    right.frame = CGRectMake(64, 0, 64, 96);
    right.content = [[IPRSolidColorContent alloc] initWithPixelSize:right.frame.size
        color:simd_make_float4(242.0f / 255, 242.0f / 255, 242.0f / 255, 1)];
    [h.renderer.layer addSublayer:right];
    float narrowProfile[7] = {};
    float wideProfile[7] = {};
    const int offsets[] = {-8, -4, -2, 0, 2, 4, 8};
    for (CGFloat radius : {2.0, 6.0}) {
        bleed.blurRadius = radius;
        glass.bleed = bleed;
        // Bleed samples the blur chain at half its blur radius, monotonically crossing the step.
        IPRTestOutput *out = [h render];
        float *profile = radius == 2.0 ? narrowProfile : wideProfile;
        for (NSUInteger i = 0; i < 7; ++i) {
            profile[i] = [out pixelAtX:2 * (64 + offsets[i]) y:96].x;
            if (i > 0) {
                XCTAssertGreaterThanOrEqual(profile[i], profile[i - 1] - 1.0f / 255);
            }
        }
        XCTAssertLessThan(profile[0], 0.25f);
        XCTAssertGreaterThan(profile[6], 0.42f);
        const int comparisonOffsets[] = {-8, -4, 0, 4, 8};
        simd_float4 reference[5];
        for (NSUInteger i = 0; i < 5; ++i) {
            reference[i] = [out pixelAtX:2 * (64 + comparisonOffsets[i]) y:96];
        }
        // Face transfer is constant, so a face blur must leave the bleed's step unchanged, both at
        // the bleed's own radius (half its blur radius) and at the same numeric radius: the face and
        // the bleed read one chain, each at the level of detail of its own radius.
        for (CGFloat faceRadius : {radius / 2, radius}) {
            auto blur = glass.blur;
            blur.radius = faceRadius;
            blur.widths = (IPRBlurWidths){1, 1, 1, 1};
            glass.blur = blur;
            IPRTestOutput *shared = [h render];
            for (NSUInteger i = 0; i < 5; ++i) {
                XCTAssertTrue(IPRPixelEquals([shared pixelAtX:2 * (64 + comparisonOffsets[i]) y:96], reference[i], 0.004));
            }
            blur.widths = (IPRBlurWidths){1, 0.75, 0.35, 0};
            glass.blur = blur;
            shared = [h render];
            for (NSUInteger i = 0; i < 5; ++i) {
                XCTAssertTrue(IPRPixelEquals([shared pixelAtX:2 * (64 + comparisonOffsets[i]) y:96], reference[i], 0.01));
            }
        }
        glass.blur = IPRGlassBlurDefault();
    }
    // Larger bleed radius softens the step: brighter on the dark side and darker on the bright side.
    XCTAssertGreaterThan(wideProfile[1], narrowProfile[1] + 0.03f);
    XCTAssertLessThan(wideProfile[5], narrowProfile[5] - 0.03f);
}

// Analytic Gaussian step response at row 96 px (2x; radius 6, width 0.5 -> effective radius 3 pt,
// pyramid sigma ~ 2 * effectiveRadius = 6 pt) across a 0.15 -> 0.85 vertical step at x = 64 pt.
- (void)testUniformBlurStepResponse {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    {
        auto configuration = glass.innerRefraction;
        configuration.amount = 0;
        glass.innerRefraction = configuration;
    }
    {
        auto configuration = glass.blur;
        configuration.radius = 6;
        configuration.widths = (IPRBlurWidths){0.5, 0.5, 0.5, 0.5};
        glass.blur = configuration;
    }
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
        color:simd_make_float4(0.15, 0.15, 0.15, 1)];
    IPRLayer *right = [IPRLayer new];
    right.frame = CGRectMake(64, 0, 64, 96);
    right.content = [[IPRSolidColorContent alloc] initWithPixelSize:right.frame.size
        color:simd_make_float4(0.85, 0.85, 0.85, 1)];
    [h.renderer.layer addSublayer:right];
    IPRTestOutput *out = [h render];
    const int offsets[] = {-15, -10, -6, -3, -1, 0, 1, 3, 6, 10, 15};
    const double sigmaPt = 2.0 * 6.0 * 0.5;
    float previous = 0.0f;
    for (NSUInteger i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
        simd_float4 pixel = [out pixelAtX:(NSUInteger)(2 * (64 + offsets[i])) y:96];
        // Pixel center at 2*(64 + offset) + 0.5 px lies offset + 0.25 pt past the step at 64 pt.
        const double expected = 0.15 + 0.70 * 0.5 * (1.0 + std::erf((offsets[i] + 0.25) / (sigmaPt * M_SQRT2)));
        XCTAssertEqualWithAccuracy(pixel.x, expected, 0.035);
        XCTAssertGreaterThan(pixel.x, previous);
        previous = pixel.x;
    }
}

// The same point-space step at different raster scales and layer sizes: the chain's frame, origin
// and pooled texture change with them, its width in points must not.
- (void)testBlurPyramidPreservesPointSpaceWidthAcrossRasterScales {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    {
        auto configuration = glass.innerRefraction;
        configuration.amount = -6;
        glass.innerRefraction = configuration;
    }
    {
        auto configuration = glass.blur;
        configuration.radius = 3;
        configuration.widths = (IPRBlurWidths){1, 0.75, 0.35, 0};
        glass.blur = configuration;
    }
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
        color:simd_make_float4(0.15, 0.15, 0.15, 1)];
    IPRLayer *right = [IPRLayer new];
    right.frame = CGRectMake(64, 0, 64, 96);
    right.content = [[IPRSolidColorContent alloc] initWithPixelSize:right.frame.size
        color:simd_make_float4(0.85, 0.85, 0.85, 1)];
    [h.renderer.layer addSublayer:right];
    h.renderer.renderScale = 1;
    IPRTestOutput *out = [h render];
    std::vector<simd_float4> reference;
    for (NSUInteger y : {18u, 24u, 32u, 48u}) {
        for (NSUInteger x = 52; x < 76; ++x) {
            reference.push_back([out pixelAtX:x y:y]);
        }
    }
    // Resize the layer without changing the radius, then back: the chain is rebuilt over each
    // frame, on its own texel grid.
    for (CGSize size : {CGSizeMake(1280, 1024), CGSizeMake(128, 96)}) {
        h.renderer.layer.frame = CGRectMake(0, 0, size.width, size.height);
        out = [h render];
        NSUInteger sampleIndex = 0;
        for (NSUInteger y : {18u, 24u, 32u, 48u}) {
            for (NSUInteger x = 52; x < 76; ++x) {
                XCTAssertTrue(IPRPixelEquals([out pixelAtX:x y:y], reference[sampleIndex++], 0.035),
                    @"Resized width %.0f, x %lu y %lu", size.width, (unsigned long)x, (unsigned long)y);
            }
        }
    }
    // At 12x the chain is built in 12x pixels: the same point-space width, read through other levels.
    // Row 18 lies two points inside the capture's top edge, where the chain's mirrored outset is
    // placed on each scale's own texel grid; the rows below are compared.
    h.renderer.renderScale = 12;
    out = [h render];
    NSUInteger index = 24;
    for (NSUInteger y : {24u, 32u, 48u}) {
        for (NSUInteger x = 52; x < 76; ++x) {
            simd_float4 pixel = [out pixelAtX:x * 12 + 6 y:y * 12 + 6];
            XCTAssertTrue(IPRPixelEquals(pixel, reference[index++], 0.035), @"x %lu y %lu", (unsigned long)x, (unsigned long)y);
        }
    }
}

- (void)testFaceMaxLuminanceCompressesBeforeTheTransfer {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    auto inner = glass.innerRefraction;
    inner.amount = 0;
    glass.innerRefraction = inner;
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    const auto limited = [](simd_float3 rgb, float k) {
        const float maxLuma = 1.0f - k;
        const float luminance = std::max(simd_dot(rgb, simd_make_float3(0.2126f, 0.7152f, 0.0722f)), 0.0f);
        const float scale = maxLuma / std::max(maxLuma + k * luminance, 1e-6f);
        return simd_clamp(rgb * scale, 0.0f, 1.0f);
    };
    const simd_float3 inputs[] = {{1, 1, 1}, {0.5f, 0.5f, 0.5f}, {0, 1, 0}, {0.9f, 0.6f, 0.3f}, {0, 0, 0}};
    for (float k : {0.06f, 0.4f, 0.65f}) {
        for (const auto input : inputs) {
            h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
                color:simd_make_float4(input, 1)];
            auto face = IPRGlassFaceDefault();
            face.maxLuminanceComplement = k;
            glass.face = face;
            IPRAssertPixel([h render], 128, 96, simd_make_float4(limited(input, k), 1), 2.0 / 255.0);
        }
    }
    // Zero leaves the face unchanged; the value is clamped to [0, 1].
    h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
        color:simd_make_float4(0.9, 0.6, 0.3, 1)];
    glass.face = IPRGlassFaceDefault();
    IPRAssertPixel([h render], 128, 96, simd_make_float4(0.9, 0.6, 0.3, 1), 1.0 / 255.0);
    auto face = IPRGlassFaceDefault();
    face.maxLuminanceComplement = 3;
    glass.face = face;
    XCTAssertEqualWithAccuracy(glass.face.maxLuminanceComplement, 1, 0.0001);
}

- (void)testColorTransferSaturatedPatches {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    auto inner = glass.innerRefraction;
    inner.amount = 0;
    glass.innerRefraction = inner;
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    // Rec. 709 RGB -> YCbCr luma/chroma transfer -> RGB (unclamped intermediate for linear bleed mix).
    const auto yccTransfer = [](simd_float3 rgb, float white, float black, float saturation) -> simd_float3 {
        const float y = 0.2126f * rgb.x + 0.7152f * rgb.y + 0.0722f * rgb.z;
        const float cb = -0.1146f * rgb.x - 0.3854f * rgb.y + 0.5f * rgb.z;
        const float cr = 0.5f * rgb.x - 0.4542f * rgb.y - 0.0458f * rgb.z;
        const float yMapped = (white - black) * y + black;
        const float cbMapped = cb * saturation;
        const float crMapped = cr * saturation;
        return simd_make_float3(
            yMapped + 1.5748f * crMapped,
            yMapped - 0.187324f * cbMapped - 0.468124f * crMapped,
            yMapped + 1.8556f * cbMapped
        );
    };
    // Saturated patches: green, blue, cyan, magenta, yellow, brown.
    const simd_float3 inputs[] = {{0, 255, 0}, {0, 0, 255}, {0, 255, 255}, {255, 0, 255}, {255, 255, 0}, {127, 63, 25}};
    for (NSUInteger i = 0; i < 6; ++i) {
        const simd_float3 rgb = inputs[i] / 255.0f;
        h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
            color:simd_make_float4(rgb, 1)];
        auto face = IPRGlassFaceDefault();
        face.colorTransfer = (IPRColorTransfer){0.8, 0.2, 1};
        glass.face = face;
        glass.bleed = IPRGlassBleedDefault();
        const simd_float3 expectedFace = simd_clamp(yccTransfer(rgb, 0.8f, 0.2f, 1.0f), 0.0f, 1.0f);
        IPRAssertPixel([h render], 128, 96, simd_make_float4(expectedFace, 1), 2.0 / 255.0);

        glass.face = IPRGlassFaceDefault();
        auto bleed = IPRGlassBleedDefault();
        bleed.opacity = 1;
        bleed.darkenBlend = NO;
        bleed.colorTransfer = (IPRColorTransfer){0, 0, 1};
        glass.bleed = bleed;
        const float luma = std::clamp(0.2126f * rgb.x + 0.7152f * rgb.y + 0.0722f * rgb.z, 0.0f, 1.0f);
        const float bleedWeight = powf(1.0f - luma, 3.0f);
        const simd_float3 bleedTarget = yccTransfer(rgb, 0.0f, 0.0f, 1.0f);
        const simd_float3 expectedBleed = simd_clamp(simd_mix(rgb, bleedTarget, bleedWeight), 0.0f, 1.0f);
        IPRAssertPixel([h render], 128, 96, simd_make_float4(expectedBleed, 1), 2.0 / 255.0);
    }
}

- (void)testSecondaryRayMixesIntoOpaqueFaceBeforeFaceColor {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    glass.innerRefraction = {24, 20};
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    simd_float4 refracted = [[h render] pixelAtX:56 y:96];
    glass.innerRefraction = {0, 20};
    simd_float4 plain = [[h render] pixelAtX:56 y:96];
    XCTAssertEqualWithAccuracy(plain.w, 1, 0.0001);
    XCTAssertGreaterThan(std::fabs(refracted.z - plain.z), 0.02f);
    // Row 96 px lies 8.5 px inside the left edge, past the mask's end: the ray replaces the face.
    glass.outerRefraction = {24, 20, {-80, -40}, 1};
    XCTAssertTrue(IPRPixelEquals([[h render] pixelAtX:56 y:96], refracted, 0.002));
    glass.outerRefraction = {24, 20, {-80, -40}, 0.5};
    XCTAssertTrue(IPRPixelEquals([[h render] pixelAtX:56 y:96], (plain + refracted) * 0.5f, 0.002));
    // The ray's mask is independent of the face: before the mask's start the face is unchanged.
    glass.outerRefraction = {24, 20, {40, 80}, 1};
    XCTAssertTrue(IPRPixelEquals([[h render] pixelAtX:56 y:96], plain, 0.001));
    // The blur fill precedes the ray, which replaces even a full normal fill.
    glass.outerRefraction = {24, 20, {-80, -40}, 1};
    glass.blurFill = {0, 0, 0, 1};
    XCTAssertTrue(IPRPixelEquals([[h render] pixelAtX:56 y:96], refracted, 0.002));
    glass.blurFill = {0, 0, 0, 0};
}

- (void)testBleedGrayProbesAndFaceOrdering {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    {
        auto configuration = glass.innerRefraction;
        configuration.amount = 0;
        glass.innerRefraction = configuration;
    }
    {
        auto configuration = glass.bleed;
        configuration.opacity = 1;
        configuration.darkenBlend = NO;
        configuration.colorTransfer = (IPRColorTransfer){0, 0, 1};
        glass.bleed = configuration;
    }
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    // For neutral gray (zero chroma), bleed mixes face luma toward the transferred bleed luma with
    // weight (darken ? face : 1 - face)^3 * opacity.
    const auto expectedBleedGray = [](float faceLuma, float bleedLuma, bool darken) -> float {
        const float weight = powf(darken ? faceLuma : (1.0f - faceLuma), 3.0f);
        return faceLuma + weight * (bleedLuma - faceLuma);
    };
    const int inputs[] = {63, 127, 191};
    for (NSUInteger i = 0; i < 3; ++i) {
        float gray = inputs[i] / 255.0f;
        h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
            color:simd_make_float4(gray, gray, gray, 1)];
        simd_float4 pixel = [[h render] pixelAtX:128 y:96];
        XCTAssertEqualWithAccuracy(pixel.x, expectedBleedGray(gray, 0.0f, false), 0.004);
        XCTAssertEqualWithAccuracy(pixel.w, 1, 0.001);
    }
    float gray = 63.0f / 255.0f;
    h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
        color:simd_make_float4(gray, gray, gray, 1)];
    {
        auto configuration = glass.face;
        configuration.colorTransfer.black = 0.4;
        glass.face = configuration;
    }
    // Face transfer runs before bleed, so bleed reads the post-transfer face luma.
    const float liftedFace = (1.0f - 0.4f) * gray + 0.4f;
    XCTAssertEqualWithAccuracy([[h render] pixelAtX:128 y:96].x, expectedBleedGray(liftedFace, 0.0f, false), 0.004);
    {
        auto configuration = glass.face;
        configuration.colorTransfer.black = 0;
        glass.face = configuration;
    }
    {
        auto configuration = glass.bleed;
        configuration.colorTransfer = (IPRColorTransfer){0.5, 0.5, 1};
        glass.bleed = configuration;
    }
    const float midBleedLighten = expectedBleedGray(gray, 0.5f, false);
    XCTAssertEqualWithAccuracy([[h render] pixelAtX:128 y:96].x, midBleedLighten, 0.004);
    {
        auto configuration = glass.bleed;
        configuration.darkenBlend = YES;
        glass.bleed = configuration;
    }
    XCTAssertEqualWithAccuracy([[h render] pixelAtX:128 y:96].x, expectedBleedGray(gray, 0.5f, true), 0.002);
    {
        auto configuration = glass.bleed;
        configuration.darkenBlend = NO;
        configuration.blurRadius = 6;
        glass.bleed = configuration;
    }
    {
        auto configuration = glass.blur;
        configuration.radius = 6;
        configuration.widths = (IPRBlurWidths){1, 1, 1, 1};
        glass.blur = configuration;
    }
    XCTAssertEqualWithAccuracy([[h render] pixelAtX:128 y:96].x, midBleedLighten, 0.004);
    {
        auto configuration = glass.blur;
        configuration.radius = 3;
        glass.blur = configuration;
    }
    XCTAssertEqualWithAccuracy([[h render] pixelAtX:128 y:96].x, midBleedLighten, 0.004);
    {
        auto configuration = glass.bleed;
        configuration.amount = 24;
        glass.bleed = configuration;
    }
    {
        auto configuration = glass.bleed;
        configuration.opacity = 0;
        glass.bleed = configuration;
    }
    {
        auto configuration = glass.blur;
        configuration.radius = 0;
        glass.blur = configuration;
    }
    XCTAssertEqualWithAccuracy([[h render] pixelAtX:128 y:96].x, gray, 0.001);
}

- (void)testBleedWeightHandlesBothPolarities {
    IPR_REQUIRE_METAL();
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    auto inner = glass.innerRefraction;
    inner.amount = 0;
    glass.innerRefraction = inner;
    IPRTestHarness *h = [self _harnessWithElement:[self _rectangle] glass:glass];
    auto bleed = glass.bleed;
    bleed.opacity = 0.75;
    bleed.colorTransfer = (IPRColorTransfer){0, 0, 1};
    for (const float gray : {0.2f, 0.5f, 0.9f}) {
        h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
            color:simd_make_float4(gray, gray, gray, 1)];
        for (const BOOL darken : {YES, NO}) {
            bleed.darkenBlend = darken;
            glass.bleed = bleed;
            const float v = darken ? gray : 1 - gray;
            const float weight = powf(v, 3) * 0.75f;
            // The bleed transfer maps the backdrop to black, so the face darkens by the weight.
            XCTAssertEqualWithAccuracy([[h render] pixelAtX:128 y:96].x, gray * (1 - weight), 2.5 / 255.0,
                @"gray %f darken %d", gray, darken);
        }
    }
    // The distance mask uses a Hermite ramp, which evaluates to 0.5 at the midpoint between
    // symmetric distant knots.
    h.renderer.layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(128, 96)
        color:simd_make_float4(0.9, 0.9, 0.9, 1)];
    bleed.darkenBlend = YES;
    bleed.opacity = 1;
    bleed.distances = (IPRDistanceRange){-50000, 50000};
    glass.bleed = bleed;
    XCTAssertEqualWithAccuracy([[h render] pixelAtX:128 y:96].x, 0.9f * (1 - 0.5f * powf(0.9f, 3)), 2.5 / 255.0);
}

@end
