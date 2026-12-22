//
//  Created by ktiays on 2026/12/21.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRGradientLayer.h"
#import "include/IPRLayerImageContent.h"
#include "Rendering/FrameMetrics.h"
#include <cmath>
#include <utility>
#include <vector>

@interface IPRGradientLayerTests : XCTestCase
@end

@implementation IPRGradientLayerTests

namespace {

CGImageRef makePatternImage(size_t width, size_t height) {
    std::vector<uint8_t> bytes(width * height * 4);
    for (size_t y = 0; y < height; ++y) {
        for (size_t x = 0; x < width; ++x) {
            uint8_t *p = bytes.data() + (y * width + x) * 4;
            p[0] = ((x / 8 + y / 8) & 1) ? 255 : 40;
            p[1] = static_cast<uint8_t>(y * 5);
            p[2] = static_cast<uint8_t>(x * 5);
            p[3] = 255;
        }
    }
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(
        bytes.data(),
        width,
        height,
        8,
        width * 4,
        space,
        kCGBitmapByteOrder32Little | (CGBitmapInfo)kCGImageAlphaPremultipliedFirst
    );
    CGImageRef image = CGBitmapContextCreateImage(context);
    CGContextRelease(context);
    CGColorSpaceRelease(space);
    return image;
}

IPRLayer *makeImageLayer(CGRect frame, double scale) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    CGImageRef image = makePatternImage(
        static_cast<size_t>(frame.size.width * scale),
        static_cast<size_t>(frame.size.height * scale)
    );
    layer.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    CGImageRelease(image);
    return layer;
}

std::vector<IPRColor> makeThirtyStops() {
    std::vector<IPRColor> colors;
    for (int index = 0; index < 30; ++index) {
        const double alpha = index % 7 == 3 ? 0.0 : static_cast<double>((index * 37) % 29) / 28.0;
        colors.push_back(IPRColorMake(1, 1, 1, static_cast<float>(alpha)));
    }
    return colors;
}

NSArray<NSNumber *> *makeUniformLocations(int count) {
    NSMutableArray<NSNumber *> *locations = [NSMutableArray array];
    for (int index = 0; index < count; ++index) {
        [locations addObject:@(static_cast<double>(index) / (count - 1))];
    }
    return locations;
}

std::pair<uint64_t, uint64_t> surfacesAndPasses(const ipr::FrameMetrics &metrics) {
    uint64_t surfaces = 0;
    uint64_t passes = 0;
    for (const auto &totals : metrics.reasons) {
        surfaces += totals.surfaces;
        passes += totals.passes;
    }
    return {surfaces, passes};
}

} // namespace

/// A gradient layer's fill is a composite draw of its layer: drawing one adds no offscreen surface and no
/// pass to a frame, whatever its colors do from frame to frame.
- (void)testGradientFillAddsNoSurfaceOrPass {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 96, 96);
    [root addSublayer:makeImageLayer(CGRectMake(0, 0, 96, 96), 1)];
    IPRTestHarness *plain = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [plain.renderer _setRasterCacheEnabled:NO];
    [plain render];
    const auto baseline = [plain.renderer _lastFrameMetrics];

    IPRGradientLayer *mask = [IPRGradientLayer new];
    mask.frame = CGRectMake(4, 12, 88, 72);
    mask.type = IPRGradientLayerTypeRadial;
    mask.startPoint = CGPointMake(0.5, 0.5);
    mask.endPoint = CGPointMake(1, 1);
    auto initialColors = makeThirtyStops();
    [mask setColors:initialColors.data() count:initialColors.size()];
    mask.locations = makeUniformLocations(30);
    mask.noiseScale = 1;
    mask.cornerRadius = 30;
    [root addSublayer:mask];

    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRasterCacheEnabled:NO];
    for (int frame = 0; frame < 4; ++frame) {
        auto colors = makeThirtyStops();
        for (size_t index = 0; index < colors.size(); ++index) {
            colors[index].alpha = static_cast<float>(std::fmod(colors[index].alpha + 0.13 * (frame + 1), 1.0));
        }
        [mask setColors:colors.data() count:colors.size()];
        [harness render];
        const auto metrics = [harness.renderer _lastFrameMetrics];
        XCTAssertEqual(surfacesAndPasses(metrics).first, surfacesAndPasses(baseline).first, @"frame %d: no surface beyond the scene's own", frame);
        XCTAssertEqual(surfacesAndPasses(metrics).second, surfacesAndPasses(baseline).second, @"frame %d: no pass beyond the scene's own", frame);
        XCTAssertEqual(metrics.offscreenGroups, baseline.offscreenGroups, @"frame %d: no offscreen group", frame);
    }
}

@end
