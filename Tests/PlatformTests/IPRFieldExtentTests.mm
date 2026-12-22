//
//  Created by ktiays on 2026/10/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRDisplacementMapFilter.h"
#import "include/IPRSDFLayer.h"
#import "include/IPRLayerImageContent.h"
#include <vector>

// A field covers its elements grown by its
// padding, never its SDF layer's bounds; a layer under filters that cannot draw without input
// contributes only what its sublayers draw.

namespace {

IPRLayer *makePattern(CGFloat side) {
    const size_t size = (size_t)side;
    std::vector<uint8_t> bytes(size * size * 4);
    for (size_t y = 0; y < size; ++y) {
        for (size_t x = 0; x < size; ++x) {
            const size_t i = (y * size + x) * 4;
            bytes[i] = (uint8_t)(x * 7);
            bytes[i + 1] = (uint8_t)(y * 5);
            bytes[i + 2] = (uint8_t)((x + y) * 3);
            bytes[i + 3] = 255;
        }
    }
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(bytes.data(), size, size, 8, size * 4, space, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGImageRef image = CGBitmapContextCreateImage(context);
    IPRLayer *layer = [IPRLayer new];
    layer.frame = CGRectMake(0, 0, side, side);
    layer.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    CGImageRelease(image);
    CGContextRelease(context);
    CGColorSpaceRelease(space);
    return layer;
}

struct LensScene {
    IPRLayer *root;
    IPRLayer *lens;
    IPRSDFLayer *field;
    NSArray<IPRSDFElementLayer *> *elements;
};

// A pattern under a lens: a group of one pattern copy, blurred and displaced through a glass
// displacement field of two small rounded rectangles, as the menu morph's lensing layer is.
// `fieldBounds` and `lensBounds` are the SDF layer's and the lens group's frames.
LensScene makeLens(CGFloat side, CGRect fieldFrame, CGRect lensFrame, CGFloat gaussianRadius) {
    LensScene scene;
    scene.root = [IPRLayer new];
    scene.root.frame = CGRectMake(0, 0, side, side);
    scene.lens = [IPRLayer new];
    scene.lens.frame = lensFrame;
    IPRLayer *content = makePattern(side);
    content.frame = CGRectMake(-lensFrame.origin.x, -lensFrame.origin.y, side, side);
    [scene.lens addSublayer:content];
    scene.field = [IPRSDFLayer new];
    scene.field.frame = fieldFrame;
    scene.field.smoothness = 0;
    scene.field.gaussianRadius = gaussianRadius;
    NSMutableArray<IPRSDFElementLayer *> *elements = [NSMutableArray array];
    for (const CGRect rect : {CGRectMake(300, 280, 60, 40), CGRectMake(330, 330, 90, 120)}) {
        const CGRect frame = CGRectMake(rect.origin.x - fieldFrame.origin.x - lensFrame.origin.x,
            rect.origin.y - fieldFrame.origin.y - lensFrame.origin.y, rect.size.width, rect.size.height);
        IPRSDFElementLayer *element = IPRMakeSDFElement(frame, 16, IPRCornerCurveCircular);
        [scene.field addSublayer:element];
        [elements addObject:element];
    }
    scene.elements = elements;
    IPRSDFGlassDisplacementEffect *effect = [IPRSDFGlassDisplacementEffect new];
    effect.height = 20;
    scene.field.effect = effect;
    scene.field.compositesInParent = NO;
    [scene.lens addSublayer:scene.field];
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 2;
    IPRDisplacementMapFilter *warp = [IPRDisplacementMapFilter new];
    warp.map = scene.field;
    warp.amount = -24;
    scene.lens.filters = @[blur, warp];
    [scene.root addSublayer:scene.lens];
    return scene;
}

NSData *renderLens(const LensScene &scene, CGFloat scale, ipr::FrameMetrics *metrics) {
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:scene.root renderScale:scale];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness.renderer _setRecordsFrameMetrics:YES];
    IPRTestOutput *output = [harness render];
    if (metrics) {
        *metrics = [harness.renderer _lastFrameMetrics];
    }
    return [output readback];
}

} // namespace

@interface IPRFieldExtentTests : XCTestCase
@end

@implementation IPRFieldExtentTests

// Empty bounds at the origin and full-canvas bounds on an SDF layer and its lens render the same
// pixels whether the field is blurred or not.
- (void)testFieldAndLensBoundsDoNotChangeThePixels {
    IPR_REQUIRE_METAL();
    for (CGFloat radius : {0.0, 4.0}) {
        for (CGFloat scale : {1.0, 2.0}) {
            const LensScene windowSized = makeLens(640, CGRectMake(0, 0, 640, 640), CGRectMake(0, 0, 640, 640), radius);
            const LensScene empty = makeLens(640, CGRectZero, CGRectZero, radius);
            NSData *windowPixels = renderLens(windowSized, scale, nullptr);
            NSData *emptyPixels = renderLens(empty, scale, nullptr);
            XCTAssertNotNil(windowPixels);
            XCTAssertEqualObjects(windowPixels, emptyPixels, @"radius %.0f, scale %.0f", radius, scale);
            // The lens shows the pattern inside the field's coverage and nothing outside it.
            const uint8_t *bytes = (const uint8_t *)emptyPixels.bytes;
            const size_t width = (size_t)(640 * scale);
            const auto alpha = [&](CGFloat x, CGFloat y) {
                return bytes[((size_t)(y * scale) * width + (size_t)(x * scale)) * 4 + 3];
            };
            XCTAssertEqual(alpha(375, 400), 255, @"radius %.0f, scale %.0f", radius, scale);
            XCTAssertEqual(alpha(100, 100), 0, @"radius %.0f, scale %.0f", radius, scale);
        }
    }
}

// A filtered group with bounds far larger than what it draws allocates the drawn extent grown
// by its filters' reach, not its bounds.
- (void)testFilteredGroupAllocatesItsDrawnExtent {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 640, 640);
    IPRLayer *group = [IPRLayer new];
    group.frame = root.bounds;
    IPRLayer *content = makePattern(40);
    content.frame = CGRectMake(300, 300, 40, 40);
    [group addSublayer:content];
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 2;
    group.filters = @[blur];
    [root addSublayer:group];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness.renderer _setRecordsFrameMetrics:YES];
    IPRTestOutput *output = [harness render];
    const ipr::FrameMetrics metrics = [harness.renderer _lastFrameMetrics];
    // The content grown by the blur's 6-point halo on each side, rounded to whole pixels.
    XCTAssertGreaterThan(metrics.offscreenPixels, 0u);
    XCTAssertLessThanOrEqual(metrics.offscreenPixels, (uint64_t)(54 * 54));
    XCTAssertGreaterThan([output pixelAtX:320 y:320].w, 0.99);
    XCTAssertEqualWithAccuracy([output pixelAtX:100 y:100].w, 0, 1e-6);
}

// A filtered layer with empty bounds at the origin does not pull
// its raster to the origin: a rectangle without area adds nothing to the box.
- (void)testFilteredLayerWithEmptyBoundsAtTheOriginKeepsItsRasterAtItsContent {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 640, 640);
    IPRLayer *group = [IPRLayer new];
    group.anchorPoint = CGPointZero;
    group.bounds = CGRectZero;
    group.position = CGPointZero;
    IPRLayer *content = makePattern(40);
    content.frame = CGRectMake(300, 300, 40, 40);
    [group addSublayer:content];
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 2;
    group.filters = @[blur];
    [root addSublayer:group];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness.renderer _setRecordsFrameMetrics:YES];
    IPRTestOutput *output = [harness render];
    const ipr::FrameMetrics metrics = [harness.renderer _lastFrameMetrics];
    // The content grown by the blur's halo, not the 346 x 346 points from the origin.
    XCTAssertGreaterThan(metrics.offscreenPixels, 0u);
    XCTAssertLessThanOrEqual(metrics.offscreenPixels, (uint64_t)(54 * 54));
    XCTAssertGreaterThan([output pixelAtX:320 y:320].w, 0.99);
}

// The lens of `makeLens` with window-sized bounds, at blur radii 0 and 4 and scales 1 to 3:
// `IPR_FIELD_EXTENT_DUMP=<dir>` writes each readback (RGBA, premultiplied) for offline
// inspection. Without it the scene is only required to render.
- (void)testWindowSizedLensRendersForTheBoundedComparison {
    IPR_REQUIRE_METAL();
    for (CGFloat radius : {0.0, 4.0}) {
        for (CGFloat scale : {1.0, 2.0, 3.0}) {
            const LensScene scene = makeLens(640, CGRectMake(0, 0, 640, 640), CGRectMake(0, 0, 640, 640), radius);
            NSData *pixels = renderLens(scene, scale, nullptr);
            XCTAssertEqual(pixels.length, (NSUInteger)(640 * scale * 640 * scale * 4));
            if (const char *directory = getenv("IPR_FIELD_EXTENT_DUMP")) {
                char path[1024];
                snprintf(path, sizeof(path), "%s/lens-r%.0f-s%.0f.rgba", directory, radius, scale);
                [pixels writeToFile:[NSString stringWithUTF8String:path] atomically:NO];
            }
        }
    }
}

@end
