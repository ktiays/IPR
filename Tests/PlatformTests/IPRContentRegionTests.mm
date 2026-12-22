//
//  Created by ktiays on 2026/9/25.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRPath.h"
#import "include/IPRPortalLayer.h"
#import "include/IPRShapeLayer.h"
#include "Diagnostics/Diagnostics.h"
#include <string>

/// A 100 point wide column of one 40 point row repeated down `height` points: a circle and a
/// triangle per row.
static IPRShapeLayer *patternShape(CGFloat height) {
    IPRShapeLayer *shape = [IPRShapeLayer new];
    shape.frame = CGRectMake(0, 0, 100, height);
    IPRPath *path = [IPRPath new];
    for (CGFloat y = 0; y + 40 <= height; y += 40) {
        [path appendPath:[IPRPath pathWithEllipseInRect:CGRectMake(14, y + 8, 24, 24)]];
        [path moveToPoint:CGPointMake(60, y + 6)];
        [path addLineToPoint:CGPointMake(92, y + 20)];
        [path addLineToPoint:CGPointMake(62, y + 34)];
        [path closeSubpath];
    }
    shape.path = path;
    shape.fills = YES;
    shape.fillColor = IPRColorMake(0.9, 0.2, 0.1, 1);
    return shape;
}

/// A 100 x 600 point viewport that clips the pattern and is scrolled to `offset`.
static IPRLayer *viewportScene(CGFloat height, CGFloat offset, IPRLayer **viewportOut = nullptr) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 100, 600);
    IPRLayer *viewport = [IPRLayer new];
    viewport.frame = CGRectMake(0, 0, 100, 600);
    viewport.clipToBounds = YES;
    viewport.bounds = CGRectMake(0, offset, 100, 600);
    [viewport addSublayer:patternShape(height)];
    [root addSublayer:viewport];
    if (viewportOut) {
        *viewportOut = viewport;
    }
    return root;
}

/// A 100 pixel wide opaque image whose rows `first` to `first + height` of a taller image encode
/// their own coordinates: red and green are the row, blue the column.
static CGImageRef createRowImage(size_t first, size_t height) {
    const size_t width = 100;
    std::vector<uint8_t> pixels(width * height * 4);
    for (size_t y = 0; y < height; ++y) {
        const size_t row = first + y;
        for (size_t x = 0; x < width; ++x) {
            uint8_t *p = pixels.data() + (y * width + x) * 4;
            p[0] = (uint8_t)(row & 0xFF);
            p[1] = (uint8_t)((row >> 8) & 0xFF);
            p[2] = (uint8_t)(x * 2);
            p[3] = 255;
        }
    }
    CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
    CGContextRef bitmap = CGBitmapContextCreate(pixels.data(), width, height, 8, width * 4, colorSpace, kCGImageAlphaPremultipliedLast);
    CGImageRef image = CGBitmapContextCreateImage(bitmap);
    CGContextRelease(bitmap);
    CGColorSpaceRelease(colorSpace);
    return image;
}

/// A 100 x 600 point viewport scrolled to `offset` over an image layer of `height` points at 1x.
static IPRLayer *imageViewportScene(CGImageRef image, CGFloat height, CGFloat offset, IPRLayer **viewportOut) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 100, 600);
    IPRLayer *viewport = [IPRLayer new];
    viewport.frame = CGRectMake(0, 0, 100, 600);
    viewport.clipToBounds = YES;
    viewport.bounds = CGRectMake(0, offset, 100, 600);
    IPRLayer *picture = [IPRLayer new];
    picture.frame = CGRectMake(0, 0, 100, height);
    picture.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    [viewport addSublayer:picture];
    [root addSublayer:viewport];
    *viewportOut = viewport;
    return root;
}

/// Ways a group is drawn offscreen: its filters, or group opacity over overlapping children.
typedef NS_ENUM(NSInteger, IPRGroupKind) {
    IPRGroupKindBlur,
    IPRGroupKindOpacity,
    IPRGroupKindShadow,
};

/// A 100 x 600 point viewport scrolled to `offset` over a group of `height` points drawn offscreen:
/// the pattern, blurred, shadowed 200 points below it, or twice at group opacity 0.5, 20 points apart.
static IPRLayer *groupViewportScene(IPRGroupKind kind, CGFloat height, CGFloat offset, IPRLayer **viewportOut) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 100, 600);
    IPRLayer *viewport = [IPRLayer new];
    viewport.frame = CGRectMake(0, 0, 100, 600);
    viewport.clipToBounds = YES;
    viewport.bounds = CGRectMake(0, offset, 100, 600);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(0, 0, 100, height);
    [group addSublayer:patternShape(height)];
    switch (kind) {
        case IPRGroupKindBlur: {
            IPRBlurFilter *blur = [IPRBlurFilter new];
            blur.radius = 2;
            group.filters = @[blur];
            break;
        }
        case IPRGroupKindOpacity: {
            IPRShapeLayer *second = patternShape(height);
            second.frame = CGRectMake(0, 20, 100, height);
            second.fillColor = IPRColorMake(0.1, 0.3, 0.9, 1);
            [group addSublayer:second];
            group.opacity = 0.5;
            break;
        }
        case IPRGroupKindShadow: {
            // An image shadow (no path). 600 px at 3x: farther than the window's margin, so only the shadow's
            // reach keeps the rows casting it.
            group.shadowRadius = 2;
            group.shadowOffset = CGSizeMake(0, 200);
            group.shadowOpacity = 0.8;
            break;
        }
    }
    [viewport addSublayer:group];
    [root addSublayer:viewport];
    *viewportOut = viewport;
    return root;
}

/// The largest difference of any byte between two readbacks of the same size.
static int largestByteDifference(NSData *a, NSData *b) {
    if (a.length != b.length) {
        return 256;
    }
    const uint8_t *p = static_cast<const uint8_t *>(a.bytes);
    const uint8_t *q = static_cast<const uint8_t *>(b.bytes);
    int largest = 0;
    for (NSUInteger index = 0; index < a.length; ++index) {
        largest = std::max(largest, std::abs(int(p[index]) - int(q[index])));
    }
    return largest;
}

/// Counts reports of a draw its content window does not cover while it is alive. Created after
/// the harness, whose renderer installs the system log sink once per process.
class UncoveredDrawCounter {
public:
    UncoveredDrawCounter() : sink_([this](const ipr::Diagnostic &diagnostic) {
        if (std::string(diagnostic.message).find("does not cover a draw") != std::string::npos) {
            ++count_;
        }
    }) {}
    int count() const {
        return count_;
    }
private:
    int count_ = 0;
    ipr::ScopedDiagnosticSink sink_;
};

@interface IPRContentRegionTests : XCTestCase
@end

@implementation IPRContentRegionTests

/// The 680 point pattern stays in the shared atlas at 3x (2040 px); the viewport at offset 0 shows
/// what every offset on a row boundary shows.
- (NSData *)referenceWithFilters:(NSArray<id<IPRFilter>> *)filters {
    IPRLayer *viewport = nil;
    IPRLayer *root = viewportScene(680, 0, &viewport);
    viewport.filters = filters;
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:3];
    [harness.renderer _setRecordsFrameMetrics:YES];
    NSData *pixels = [[[harness render] readback] copy];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dedicatedSlots, 0u, @"the reference is not rendered by region");
    return pixels;
}

// Tall patterns, including one past the texture limit (20000 points is 60000 px at 3x), draw the
// same pixels as the short reference at their top, middle and bottom, from a texture bounded by
// the viewport rather than by their height.
- (void)testTallPatternsMatchAShortReferenceAtTopMiddleAndBottom {
    IPR_REQUIRE_METAL();
    NSData *reference = [self referenceWithFilters:nil];
    for (NSNumber *height in @[@3000, @5000, @20000]) {
        const CGFloat h = height.doubleValue;
        IPRLayer *viewport = nil;
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:viewportScene(h, 0, &viewport) renderScale:3];
        [harness.renderer _setRecordsFrameMetrics:YES];
        UncoveredDrawCounter uncovered;
        for (NSNumber *offset in @[@0, @(std::floor(h / 80) * 40), @(h - 600)]) {
            viewport.bounds = CGRectMake(0, offset.doubleValue, 100, 600);
            NSData *pixels = [[harness render] readback];
            XCTAssertLessThanOrEqual(largestByteDifference(pixels, reference), 2, @"height %@ offset %@", height, offset);
            const auto metrics = [harness.renderer _lastFrameMetrics];
            XCTAssertEqual(metrics.dedicatedSlots, 1u);
            // 300 px across; the viewport's 1800 px, the window margins and granularity down.
            XCTAssertLessThanOrEqual(metrics.dedicatedSlotBytes, 300u * 3328u * 4u + (1u << 20), @"height %@ offset %@", height, offset);
        }
        XCTAssertEqual(uncovered.count(), 0);
    }
}

// Scrolling moves the window before the viewport reaches its edge and renders only the rows the
// moved window adds; the rows both windows hold are copied, and every frame draws what the short
// reference draws.
- (void)testScrollingRendersOnlyTheBandsAMovedWindowAdds {
    IPR_REQUIRE_METAL();
    NSData *reference = [self referenceWithFilters:nil];
    IPRLayer *viewport = nil;
    IPRLayer *root = viewportScene(5000, 0, &viewport);
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:3];
    [harness.renderer _setRecordsFrameMetrics:YES];
    UncoveredDrawCounter uncovered;
    [harness render];
    const auto first = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(first.atlasRasterAttempts, 1u);
    uint64_t pixels = 0;
    uint64_t moves = 0;
    for (int step = 1; step <= 40; ++step) {
        viewport.bounds = CGRectMake(0, 40 * step, 100, 600);
        [harness render];
        const auto metrics = [harness.renderer _lastFrameMetrics];
        // 300 px across; a move adds at most the window's margin and grid in rows.
        XCTAssertLessThanOrEqual(metrics.atlasRasterPixels, 300u * 768u, @"offset %d", 40 * step);
        pixels += metrics.atlasRasterPixels;
        moves += metrics.atlasRasterAttempts;
        XCTAssertLessThanOrEqual(largestByteDifference([harness.output readback], reference), 2, @"offset %d", 40 * step);
    }
    // 1600 points are 4800 rows: the moves render about as many rows as the viewport passes, not a
    // whole window each.
    XCTAssertGreaterThan(moves, 4u);
    XCTAssertLessThanOrEqual(pixels, 300u * (4800u + 768u));
    XCTAssertLessThan(pixels, moves * first.atlasRasterPixels / 2);
    XCTAssertEqual(uncovered.count(), 0);
}

// Inside an offscreen group (a filtered viewport), the region follows the group's clip.
- (void)testRegionFollowsAnOffscreenGroupsClip {
    IPR_REQUIRE_METAL();
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 2;
    NSArray<id<IPRFilter>> *filters = @[blur];
    NSData *reference = [self referenceWithFilters:filters];
    IPRLayer *viewport = nil;
    IPRLayer *root = viewportScene(5000, 2000, &viewport);
    viewport.filters = filters;
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:3];
    [harness.renderer _setRecordsFrameMetrics:YES];
    NSData *pixels = [[harness render] readback];
    XCTAssertLessThanOrEqual(largestByteDifference(pixels, reference), 2);
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dedicatedSlots, 1u);
}

// A portal replays the pattern at its own origin while the source viewport shows another part:
// the content holds a window covering both draws.
- (void)testPortalReplayAndSourceDrawsAreBothCovered {
    IPR_REQUIRE_METAL();
    NSData *reference = [self referenceWithFilters:nil];
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 200, 600);
    IPRLayer *viewport = [IPRLayer new];
    viewport.frame = CGRectMake(0, 0, 100, 600);
    viewport.clipToBounds = YES;
    viewport.bounds = CGRectMake(0, 1200, 100, 600);
    IPRShapeLayer *pattern = patternShape(5000);
    [viewport addSublayer:pattern];
    [root addSublayer:viewport];
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(100, 0, 100, 600);
    portal.clipToBounds = YES;
    portal.sourceLayer = pattern;
    [root addSublayer:portal];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:3];
    [harness.renderer _setRecordsFrameMetrics:YES];
    UncoveredDrawCounter uncovered;
    IPRTestOutput *output = [harness render];
    // Compare each half with the reference, row by row (300 px of 600 per row, 4 bytes each).
    NSData *pixels = [output readback];
    const NSUInteger rowBytes = pixels.length / 1800;
    XCTAssertEqual(rowBytes, 600u * 4u);
    int largest = 0;
    for (NSUInteger row = 0; row < 1800; ++row) {
        for (NSUInteger half = 0; half < 2; ++half) {
            NSData *slice = [pixels subdataWithRange:NSMakeRange(row * rowBytes + half * 1200, 1200)];
            NSData *expected = [reference subdataWithRange:NSMakeRange(row * 1200, 1200)];
            largest = std::max(largest, largestByteDifference(slice, expected));
        }
    }
    XCTAssertLessThanOrEqual(largest, 2);
    XCTAssertEqual(uncovered.count(), 0);
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dedicatedSlots, 1u);
}

// Tall images drawn at their own size, including one past the texture limit, show at their top,
// middle and bottom exactly the pixels of an image holding only the visible rows.
- (void)testTallImagesMatchTheirVisibleRowsAtTopMiddleAndBottom {
    IPR_REQUIRE_METAL();
    for (NSNumber *height in @[@3000, @5000, @20000]) {
        const size_t h = height.unsignedIntegerValue;
        CGImageRef image = createRowImage(0, h);
        IPRLayer *viewport = nil;
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:imageViewportScene(image, h, 0, &viewport) renderScale:1];
        CGImageRelease(image);
        [harness.renderer _setRecordsFrameMetrics:YES];
        UncoveredDrawCounter uncovered;
        for (NSNumber *offset in @[@0, @(h / 2 - 7), @(h - 600)]) {
            viewport.bounds = CGRectMake(0, offset.doubleValue, 100, 600);
            NSData *pixels = [[[harness render] readback] copy];
            const auto metrics = [harness.renderer _lastFrameMetrics];
            XCTAssertEqual(metrics.dedicatedSlots, 1u);
            XCTAssertLessThanOrEqual(metrics.dedicatedSlotBytes, 100u * 2048u * 4u + (1u << 20), @"height %@ offset %@", height, offset);

            CGImageRef rows = createRowImage(offset.unsignedIntegerValue, 600);
            IPRLayer *referenceViewport = nil;
            IPRTestHarness *reference = [IPRTestHarness harnessWithLayer:imageViewportScene(rows, 600, 0, &referenceViewport) renderScale:1];
            CGImageRelease(rows);
            XCTAssertLessThanOrEqual(largestByteDifference(pixels, [[reference render] readback]), 1, @"height %@ offset %@", height, offset);
        }
        XCTAssertEqual(uncovered.count(), 0);
    }
}

/// A short group that holds its whole raster, showing the rows a tall group shows at an offset on a
/// row boundary: `above` and `below` points of pattern lie outside the view on each side.
- (NSData *)groupReference:(IPRGroupKind)kind above:(CGFloat)above below:(CGFloat)below {
    IPRLayer *viewport = nil;
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:groupViewportScene(kind, above + 600 + below, above, &viewport) renderScale:3];
    [harness.renderer _setRecordsFrameMetrics:YES];
    NSData *pixels = [[[harness render] readback] copy];
    // Its whole raster: the pattern and what its filters add, 300 to 336 px across.
    XCTAssertGreaterThanOrEqual([harness.renderer _lastFrameMetrics].offscreenPixels, 300u * (uint64_t)((above + 600 + below) * 3));
    return pixels;
}

// Tall groups drawn offscreen, including ones past the texture limit, hold the window of their
// raster the viewport shows plus what their filters read, and draw what a short group holding its
// whole raster draws with the same rows around the view: a blur and a shadow reach into the view
// from rows outside it, the shadow from farther than the window's margin.
- (void)testTallGroupsHoldTheWindowTheViewportShows {
    IPR_REQUIRE_METAL();
    for (IPRGroupKind kind : {IPRGroupKindBlur, IPRGroupKindOpacity, IPRGroupKindShadow}) {
        NSData *top = [self groupReference:kind above:0 below:80];
        NSData *middle = [self groupReference:kind above:240 below:80];
        NSData *bottom = [self groupReference:kind above:240 below:0];
        // Past the texture limit once, for the blur: 20000 points are 60000 px at 3x.
        NSArray<NSNumber *> *heights = kind == IPRGroupKindBlur ? @[@5000, @20000] : @[@5000];
        for (NSNumber *height in heights) {
            const CGFloat h = height.doubleValue;
            IPRLayer *viewport = nil;
            IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:groupViewportScene(kind, h, 0, &viewport) renderScale:3];
            [harness.renderer _setRecordsFrameMetrics:YES];
            const std::pair<CGFloat, NSData *> views[] = {{0, top}, {std::floor(h / 80) * 40, middle}, {h - 600, bottom}};
            for (const auto &[offset, reference] : views) {
                viewport.bounds = CGRectMake(0, offset, 100, 600);
                NSData *pixels = [[harness render] readback];
                XCTAssertLessThanOrEqual(largestByteDifference(pixels, reference), 2, @"group %ld height %@ offset %g", (long)kind, height, offset);
                // The view's 1800 px, the filters' reach on both sides (the blur's 12 points, the
                // shadow's 206) and the window's margin and grid down, and at most 400 px across,
                // against 15000 or 60000 px for the whole group.
                const auto metrics = [harness.renderer _lastFrameMetrics];
                const uint64_t reach = kind == IPRGroupKindShadow ? 618 : 36;
                const uint64_t rows = (uint64_t)std::ceil((1800 + 2 * reach + 1024) / 256.0) * 256 + 256;
                XCTAssertGreaterThan(metrics.offscreenPixels, 0u);
                XCTAssertLessThanOrEqual(metrics.offscreenPixels, 400u * rows, @"group %ld height %@ offset %g", (long)kind, height, offset);
            }
        }
    }
}

// A group scrolled within its window replays its cached raster; across a window step it holds
// another window, never the raster of the previous one.
- (void)testScrolledGroupReusesItsWindowAndNeverAnother {
    IPR_REQUIRE_METAL();
    NSData *reference = [self groupReference:IPRGroupKindOpacity above:80 below:80];
    IPRLayer *viewport = nil;
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:groupViewportScene(IPRGroupKindOpacity, 5000, 80, &viewport) renderScale:3];
    [harness.renderer _setRecordsFrameMetrics:YES];
    uint64_t hits = 0;
    for (int step = 2; step <= 32; ++step) {
        viewport.bounds = CGRectMake(0, 40 * step, 100, 600);
        [harness render];
        [harness render];
        hits += [harness.renderer _lastFrameMetrics].rasterCacheHits;
        XCTAssertLessThanOrEqual(largestByteDifference([harness.output readback], reference), 2, @"offset %d", 40 * step);
    }
    XCTAssertGreaterThan(hits, 0u);
}

@end
