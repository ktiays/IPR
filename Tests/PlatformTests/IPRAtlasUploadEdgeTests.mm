//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

//
//  Content copied into a shared atlas slot keeps its last column and row: opaque solid images of odd
//  pixel sizes, whose slots end inside the atlas's tiles, each fill all of their pixels with one
//  color, over several fresh renderers (each with its own atlas, so every slot is uploaded again).
//  A blit of a sub-rectangle into a compressed render target can leave the texels at its edge
//  without the blit's values under GPU load. Path coverage and signed-distance slots are compared between two
//  cold renderers, and a backdrop group's snapshot of the frame is read at the window's last column
//  and row.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRColorMatrixFilter.h"
#import "include/IPRGlassBackgroundFilter.h"
#import "include/IPRPath.h"
#import "include/IPRSDFLayer.h"
#import "include/IPRShapeLayer.h"
#include "Metal/LayerRenderer.h"


#include <cstring>
#include <vector>

static CGImageRef createSolidImage(size_t width, size_t height, simd_float4 color) CF_RETURNS_RETAINED {
    std::vector<uint8_t> bytes(width * height * 4);
    for (size_t index = 0; index < width * height; ++index) {
        uint8_t *pixel = bytes.data() + index * 4;
        pixel[0] = (uint8_t)(color.z * 255);
        pixel[1] = (uint8_t)(color.y * 255);
        pixel[2] = (uint8_t)(color.x * 255);
        pixel[3] = 255;
    }
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(bytes.data(), width, height, 8, width * 4, space,
        kCGBitmapByteOrder32Little | (CGBitmapInfo)kCGImageAlphaPremultipliedFirst);
    CGImageRef image = context ? CGBitmapContextCreateImage(context) : nil;
    if (context) {
        CGContextRelease(context);
    }
    CGColorSpaceRelease(space);
    return image;
}

@interface IPRAtlasUploadEdgeTests : XCTestCase
@end

@implementation IPRAtlasUploadEdgeTests

- (void)testSolidImageSlotsKeepTheirEdgesAt3x {
    IPR_REQUIRE_METAL();
    constexpr CGFloat scale = 3;
    constexpr CGFloat canvas = 200;
    const std::vector<CGFloat> sides = {7, 11, 13, 17, 19, 23};
    struct Fill {
        CGRect frame;
        simd_float4 color;
    };
    std::vector<Fill> fills;
    CGFloat x = 1;
    CGFloat y = 1;
    CGFloat rowHeight = 0;
    for (size_t index = 0; index < 80; ++index) {
        const CGFloat width = sides[index % sides.size()];
        const CGFloat height = sides[(index / sides.size() + index) % sides.size()];
        if (x + width > canvas - 1) {
            x = 1;
            y += rowHeight + 2;
            rowHeight = 0;
        }
        if (y + height > canvas - 1) {
            break;
        }
        // Distinct opaque colors, away from black so a dropped texel cannot match.
        const float hue = (float)index / 80;
        fills.push_back({CGRectMake(x, y, width, height),
            simd_make_float4(0.25f + 0.7f * hue, 0.95f - 0.6f * hue, 0.4f + 0.5f * ((index * 7) % 11) / 10.0f, 1)});
        x += width + 2;
        rowHeight = std::max(rowHeight, height);
    }
    XCTAssertGreaterThan(fills.size(), 40u);

    for (int renderer = 0; renderer < 8; ++renderer) {
        @autoreleasepool {
            IPRLayer *root = [IPRLayer new];
            root.frame = CGRectMake(0, 0, canvas, canvas);
            for (const auto &fill : fills) {
                IPRLayer *layer = [IPRLayer new];
                layer.frame = fill.frame;
                CGImageRef image = createSolidImage((size_t)(fill.frame.size.width * scale), (size_t)(fill.frame.size.height * scale), fill.color);
                layer.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
                CGImageRelease(image);
                [root addSublayer:layer];
            }
            IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:scale];
            XCTAssertNotNil(harness);
            if (!harness) {
                return;
            }
            [harness.renderer _setRecordsFrameMetrics:YES];
            IPRTextureReadback *readback = [[IPRTextureReadback alloc] initWithTexture:[harness render].texture device:harness.device];
            size_t wrong = 0;
            NSString *first = nil;
            for (const auto &fill : fills) {
                const NSUInteger minX = (NSUInteger)(fill.frame.origin.x * scale);
                const NSUInteger minY = (NSUInteger)(fill.frame.origin.y * scale);
                const NSUInteger maxX = (NSUInteger)((fill.frame.origin.x + fill.frame.size.width) * scale);
                const NSUInteger maxY = (NSUInteger)((fill.frame.origin.y + fill.frame.size.height) * scale);
                // The fill's own centre stands for its color as the output encodes it.
                const simd_float4 expected = [readback pixelAtX:(minX + maxX) / 2 y:(minY + maxY) / 2];
                XCTAssertGreaterThan(expected.w, 0.99f);
                for (NSUInteger py = minY; py < maxY; ++py) {
                    for (NSUInteger px = minX; px < maxX; ++px) {
                        const simd_float4 actual = [readback pixelAtX:px y:py];
                        if (!IPRPixelEquals(actual, expected, 1.5f / 255.0f)) {
                            if (!first) {
                                first = [NSString stringWithFormat:@"renderer %d: pixel (%lu, %lu) of the image at (%.0f, %.0f) %.0fx%.0f is (%.3f, %.3f, %.3f, %.3f), expected (%.3f, %.3f, %.3f, %.3f)",
                                    renderer, (unsigned long)px, (unsigned long)py, fill.frame.origin.x, fill.frame.origin.y,
                                    fill.frame.size.width, fill.frame.size.height, actual.x, actual.y, actual.z, actual.w,
                                    expected.x, expected.y, expected.z, expected.w];
                            }
                            ++wrong;
                        }
                    }
                }
            }
            XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 40u);
            XCTAssertEqual(wrong, 0u, @"%zu wrong pixels; first: %@", wrong, first);
            if (wrong) {
                return;
            }
        }
    }
}

- (void)testPathAndDistanceSlotsMatchAcrossColdRenderers {
    IPR_REQUIRE_METAL();
    constexpr CGFloat scale = 3;
    IPRLayer *(^scene)(void) = ^IPRLayer * {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 200, 200);
        CGImageRef background = IPRCreateTestImage(600, 600, IPRTestImageGradient);
        root.content = [[IPRLayerImageContent alloc] initWithCGImage:background];
        CGImageRelease(background);
        const CGFloat sides[] = {7, 11, 13, 17, 19, 23};
        for (int index = 0; index < 40; ++index) {
            const CGFloat side = sides[index % 6];
            IPRShapeLayer *shape = [IPRShapeLayer new];
            shape.frame = CGRectMake(2 + (index % 8) * 24, 2 + (index / 8) * 24, side, side);
            shape.path = [IPRPath pathWithEllipseInRect:CGRectMake(0, 0, side, side)];
            shape.fillColor = IPRColorMake(0.2 + 0.015 * index, 0.8 - 0.01 * index, 0.5, 1);
            [root addSublayer:shape];
        }
        for (int index = 0; index < 3; ++index) {
            IPRBackdropLayer *panel = [IPRBackdropLayer new];
            panel.frame = CGRectMake(5 + index * 64, 130, 59, 61);
            IPRSDFLayer *shape = [IPRSDFLayer new];
            shape.effect = [IPRSDFOutputEffect new];
            [shape addSublayer:IPRMakeSDFElement(CGRectMake(3, 3, 53, 55), 9 + index, IPRCornerCurveCircular)];
            shape.frame = panel.bounds;
            [panel addSublayer:shape];
            IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
            glass.shape = shape;
            panel.filters = @[glass];
            [root addSublayer:panel];
        }
        return root;
    };
    for (int pair = 0; pair < 4; ++pair) {
        @autoreleasepool {
            IPRTextureReadback *readbacks[2];
            for (int index = 0; index < 2; ++index) {
                IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:scene() renderScale:scale];
                XCTAssertNotNil(harness);
                if (!harness) {
                    return;
                }
                [harness.renderer _setRecordsFrameMetrics:YES];
                readbacks[index] = [[IPRTextureReadback alloc] initWithTexture:[harness render].texture device:harness.device];
                XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 40u);
            }
            XCTAssertEqual(readbacks[0].data.length, readbacks[1].data.length);
            const auto *a = static_cast<const uint8_t *>(readbacks[0].data.bytes);
            const auto *b = static_cast<const uint8_t *>(readbacks[1].data.bytes);
            size_t differing = 0;
            NSUInteger firstX = 0;
            NSUInteger firstY = 0;
            for (NSUInteger index = 0; index < readbacks[0].width * readbacks[0].height; ++index) {
                if (std::memcmp(a + index * 4, b + index * 4, 4) != 0) {
                    if (!differing) {
                        firstX = index % readbacks[0].width;
                        firstY = index / readbacks[0].width;
                    }
                    ++differing;
                }
            }
            XCTAssertEqual(differing, 0u, @"pair %d: %zu pixels differ, first at (%lu, %lu)", pair, differing, (unsigned long)firstX, (unsigned long)firstY);
            if (differing) {
                return;
            }
        }
    }
}

// A frame's rasterizations share one compute encoder (path coverage and uniform fills written into
// one staging texture) and one copy encoder (those regions and the image uploads, each into its
// slot); uniform fills and images keep every texel of their slots.
- (void)testFrameRasterizationsShareOneComputeAndOneCopyEncoder {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 120, 120);
    for (int index = 0; index < 12; ++index) {
        IPRShapeLayer *shape = [IPRShapeLayer new];
        shape.frame = CGRectMake(2 + (index % 4) * 30, 2 + (index / 4) * 30, 13 + index, 11 + index);
        shape.path = index % 2 ? [IPRPath pathWithEllipseInRect:CGRectMake(0, 0, 13 + index, 11 + index)]
                               : [IPRPath pathWithRect:CGRectMake(0, 0, 13 + index, 11 + index)];
        shape.fillColor = IPRColorMake(0.1 + 0.05 * index, 0.9 - 0.05 * index, 0.3, 1);
        [root addSublayer:shape];
    }
    for (int index = 0; index < 4; ++index) {
        IPRLayer *picture = [IPRLayer new];
        picture.frame = CGRectMake(2 + index * 30, 95, 7 + index * 2, 9 + index);
        CGImageRef image = createSolidImage((size_t)(picture.frame.size.width * 3), (size_t)(picture.frame.size.height * 3), IPRBlue);
        picture.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        CGImageRelease(image);
        [root addSublayer:picture];
    }
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:3];
    XCTAssertNotNil(harness);
    if (!harness) {
        return;
    }
    // Uniform fills rasterize into the atlas instead of drawing from their color.
    [harness.renderer _cppRenderer].setSolidFillsEnabled(false);
    [harness.renderer _setRecordsFrameMetrics:YES];
    IPRTestOutput *output = [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.atlasRasterAttempts, 16u);
    XCTAssertEqual(metrics.computeEncoders, 1u);
    // The atlas uploads, and the frame's copy from the retained frame target into the drawable.
    XCTAssertEqual(metrics.blitEncoders, 2u);
    for (int index = 0; index < 12; index += 2) {
        const CGRect frame = CGRectMake(2 + (index % 4) * 30, 2 + (index / 4) * 30, 13 + index, 11 + index);
        const simd_float4 color = simd_make_float4(0.1 + 0.05 * index, 0.9 - 0.05 * index, 0.3, 1);
        // The slot's first and last texels.
        IPRAssertPixel(output, (NSUInteger)(frame.origin.x * 3), (NSUInteger)(frame.origin.y * 3), color, 0.01f);
        IPRAssertPixel(output, (NSUInteger)(CGRectGetMaxX(frame) * 3) - 1, (NSUInteger)(CGRectGetMaxY(frame) * 3) - 1, color, 0.01f);
    }
    for (int index = 0; index < 4; ++index) {
        const CGRect frame = CGRectMake(2 + index * 30, 95, 7 + index * 2, 9 + index);
        IPRAssertPixel(output, (NSUInteger)(frame.origin.x * 3), (NSUInteger)(frame.origin.y * 3), IPRBlue, 0.01f);
        IPRAssertPixel(output, (NSUInteger)(CGRectGetMaxX(frame) * 3) - 1, (NSUInteger)(CGRectGetMaxY(frame) * 3) - 1, IPRBlue, 0.01f);
    }
}

// A backdrop group whose second member is in another draw list reads a snapshot of the frame
// copied into a pooled texture; the member reaches the window's last column and row.
- (void)testGroupSnapshotKeepsTheWindowEdge {
    IPR_REQUIRE_METAL();
    constexpr CGFloat scale = 3;
    for (int renderer = 0; renderer < 8; ++renderer) {
        @autoreleasepool {
            IPRLayer *root = [IPRLayer new];
            root.frame = CGRectMake(0, 0, 67, 67);
            root.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(201, 201) color:IPRRed];
            IPRBackdropLayer *first = [IPRBackdropLayer new];
            first.frame = CGRectMake(0, 0, 20, 67);
            first.groupName = @"edge";
            [root addSublayer:first];
            IPRLayer *container = [IPRLayer new];
            container.frame = CGRectMake(20, 0, 47, 67);
            container.filters = @[[IPRIdentityFilter new]];
            IPRBackdropLayer *second = [IPRBackdropLayer new];
            second.frame = container.bounds;
            second.groupName = @"edge";
            IPRColorMatrixFilter *filter = [IPRColorMatrixFilter new];
            IPRColorMatrix matrix = IPRColorMatrixIdentity;
            matrix.m11 = 0;
            matrix.m31 = 1;
            filter.colorMatrix = matrix;
            second.filters = @[filter];
            [container addSublayer:second];
            [root addSublayer:container];
            IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:scale];
            XCTAssertNotNil(harness);
            if (!harness) {
                return;
            }
            IPRTextureReadback *readback = [[IPRTextureReadback alloc] initWithTexture:[harness render].texture device:harness.device];
            size_t wrong = 0;
            NSString *first_ = nil;
            for (NSUInteger y = 0; y < 201; ++y) {
                for (NSUInteger x = 60; x < 201; ++x) {
                    const simd_float4 actual = [readback pixelAtX:x y:y];
                    if (!IPRPixelEquals(actual, IPRBlue, 1.5f / 255.0f)) {
                        if (!first_) {
                            first_ = [NSString stringWithFormat:@"renderer %d: (%lu, %lu) is (%.3f, %.3f, %.3f, %.3f)", renderer,
                                (unsigned long)x, (unsigned long)y, actual.x, actual.y, actual.z, actual.w];
                        }
                        ++wrong;
                    }
                }
            }
            XCTAssertEqual(wrong, 0u, @"%zu pixels are not blue; first: %@", wrong, first_);
            if (wrong) {
                return;
            }
        }
    }
}

@end
