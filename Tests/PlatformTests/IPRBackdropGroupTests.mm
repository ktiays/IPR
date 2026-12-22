//
//  Created by ktiays on 2026/9/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRColorMatrixFilter.h"
#import "include/IPRGlassBackgroundFilter.h"
#import "include/IPRLuminanceCurveMapFilter.h"
#import "include/IPRSDFLayer.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRPortalLayer.h"
#include "Metal/LayerRenderer.h"
#include <cmath>

/// Backdrop groups: members with the same `groupName` share the capture taken at the group's first
/// member in drawing order, so a later member never shows what was drawn after the first one.
@interface IPRBackdropGroupTests : XCTestCase
@end

@implementation IPRBackdropGroupTests

static IPRLayer *groupSolid(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

static IPRLayer *groupRoot(void) {
    return groupSolid(CGRectMake(0, 0, 64, 64), IPRRed);
}

static IPRBackdropLayer *groupMember(CGRect frame, NSString *name, NSArray<id<IPRFilter>> *filters = @[]) {
    IPRBackdropLayer *layer = [IPRBackdropLayer new];
    layer.frame = frame;
    layer.groupName = name;
    layer.filters = filters;
    return layer;
}

/// Red becomes blue; everything else is unchanged.
static IPRColorMatrixFilter *redToBlue(void) {
    IPRColorMatrixFilter *filter = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = 0;
    matrix.m31 = 1;
    filter.colorMatrix = matrix;
    return filter;
}

- (IPRTestOutput *)_render:(IPRLayer *)root {
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    return [harness render];
}

- (void)testDistantMembersFilterTheirOwnPortionOfAScaledGroupCapture {
    IPR_REQUIRE_METAL();
    IPRLayer *root = groupSolid(CGRectMake(0, 0, 192, 64), IPRRed);
    [root addSublayer:groupSolid(CGRectMake(96, 0, 96, 64), IPRGreen)];
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 3;
    blur.normalizesEdges = YES;
    IPRColorMatrixFilter *greenToBlue = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m22 = 0;
    matrix.m32 = 1;
    greenToBlue.colorMatrix = matrix;
    IPRBackdropLayer *first = groupMember(CGRectMake(8, 8, 56, 48), @"wallpaper", @[redToBlue(), blur]);
    IPRBackdropLayer *second = groupMember(CGRectMake(128, 8, 56, 48), @"wallpaper", @[greenToBlue, blur]);
    for (IPRBackdropLayer *panel in @[first, second]) {
        panel.scale = 0.25;
        [root addSublayer:panel];
    }
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    IPRTestOutput *out = [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].backdropCaptures, 1u);
    IPRAssertPixel(out, 36, 32, IPRBlue, 0.02f);
    IPRAssertPixel(out, 156, 32, IPRBlue, 0.02f);
    IPRAssertPixel(out, 80, 32, IPRRed, 0.01f);
    IPRAssertPixel(out, 112, 32, IPRGreen, 0.01f);
}

- (void)testGroupNameDefaultsToNilAndCopies {
    IPRBackdropLayer *layer = [IPRBackdropLayer new];
    XCTAssertNil(layer.groupName);
    NSMutableString *name = [NSMutableString stringWithString:@"glass"];
    layer.groupName = name;
    [name appendString:@"-changed"];
    XCTAssertEqualObjects(layer.groupName, @"glass");
    layer.groupName = nil;
    XCTAssertNil(layer.groupName);
}

// A green marker drawn between two members: the later member shows the backdrop as it was at the
// first member (red), hiding the marker; ungrouped, it captures the marker and draws nothing.
- (void)testLaterMembersDoNotSeeWhatWasDrawnAfterTheFirst {
    IPR_REQUIRE_METAL();
    for (NSString *name : @[@"", @"g"]) {
        NSString *group = name.length ? name : nil;
        IPRLayer *root = groupRoot();
        [root addSublayer:groupMember(CGRectMake(0, 0, 32, 64), group)];
        [root addSublayer:groupSolid(CGRectMake(40, 16, 16, 16), IPRGreen)];
        [root addSublayer:groupMember(CGRectMake(32, 0, 32, 64), group)];
        IPRTestOutput *out = [self _render:root];
        IPRAssertPixel(out, 48, 24, group ? IPRRed : IPRGreen, .01f);
        IPRAssertPixel(out, 16, 24, IPRRed, .01f);
    }
}

// Overlapping members: the later one does not see the first one's result.
- (void)testOverlappingMembersDoNotSeeEachOther {
    IPR_REQUIRE_METAL();
    for (NSString *name : @[@"", @"g"]) {
        NSString *group = name.length ? name : nil;
        IPRLayer *root = groupRoot();
        [root addSublayer:groupMember(CGRectMake(0, 0, 48, 64), group, @[redToBlue()])];
        [root addSublayer:groupMember(CGRectMake(32, 0, 32, 64), group)];
        IPRTestOutput *out = [self _render:root];
        IPRAssertPixel(out, 16, 24, IPRBlue, .01f);
        IPRAssertPixel(out, 40, 24, group ? IPRRed : IPRBlue, .01f);
    }
}

// Depth is irrelevant: a member nested in a plain container shares the capture, whether it is the
// first or a later member.
- (void)testNestedMembersShareTheCapture {
    IPR_REQUIRE_METAL();
    for (int laterNested = 0; laterNested < 2; ++laterNested) {
        IPRLayer *root = groupRoot();
        IPRLayer *container = [IPRLayer new];
        container.frame = laterNested ? CGRectMake(32, 0, 32, 64) : CGRectMake(0, 0, 32, 64);
        [container addSublayer:groupMember(CGRectMake(0, 0, 32, 64), @"g")];
        IPRBackdropLayer *other = groupMember(laterNested ? CGRectMake(0, 0, 32, 64) : CGRectMake(32, 0, 32, 64), @"g");
        if (laterNested) {
            [root addSublayer:other];
            [root addSublayer:groupSolid(CGRectMake(40, 16, 16, 16), IPRGreen)];
            [root addSublayer:container];
        } else {
            [root addSublayer:container];
            [root addSublayer:groupSolid(CGRectMake(40, 16, 16, 16), IPRGreen)];
            [root addSublayer:other];
        }
        IPRAssertPixel([self _render:root], 48, 24, IPRRed, .01f);
    }
}

- (void)testPortalAllowsBackdropGroupsDefaultsToNo {
    IPRPortalLayer *portal = [IPRPortalLayer new];
    XCTAssertFalse(portal.allowsBackdropGroups);
    portal.allowsBackdropGroups = YES;
    XCTAssertTrue(portal.allowsBackdropGroups);
}

// Two replays of one named backdrop with a green marker drawn between them: the later replay
// shares the earlier one's capture (red, mapped to blue, hiding the marker) only when both portals
// allow backdrop groups (`allowsBackdropGroups`); otherwise it captures the marker. Placements: in
// the frame; with a filter on the portals, so each replay draws into its own accumulator over the
// frame; and under scaled
// containers, the first replay beside another backdrop, so it captures from the container's
// capture surface while the second captures from the frame.
- (void)testPortalReplaysShareTheirGroupOnlyWhenAllowed {
    IPR_REQUIRE_METAL();
    for (int placement = 0; placement < 3; ++placement) {
        for (int allows = 0; allows < 4; ++allows) {
            const bool scaled = placement == 2;
            const CGFloat size = scaled ? 32 : 64;
            IPRLayer *source = [IPRLayer new];
            source.frame = CGRectMake(0, 0, size, size);
            [source addSublayer:groupMember(CGRectMake(0, 0, size, size), @"g", @[redToBlue()])];
            IPRLayer *root = groupRoot();
            NSMutableArray<IPRLayer *> *placed = [NSMutableArray array];
            for (int index = 0; index < 2; ++index) {
                IPRPortalLayer *portal = [IPRPortalLayer new];
                portal.frame = CGRectMake(0, 0, size, size);
                portal.sourceLayer = source;
                portal.allowsBackdropGroups = (allows >> index) & 1;
                if (placement == 1) {
                    portal.filters = @[[IPRIdentityFilter new]];
                }
                if (!scaled) {
                    [placed addObject:portal];
                    continue;
                }
                IPRLayer *container = [IPRLayer new];
                container.anchorPoint = CGPointZero;
                container.frame = CGRectMake(0, 0, size, size);
                container.transform = CATransform3DMakeScale(2, 2, 1);
                [container addSublayer:portal];
                if (index == 0) {
                    // A second reader of the destination: the container takes a capture surface.
                    [container addSublayer:groupMember(CGRectMake(0, 0, 1, 1), nil)];
                }
                [placed addObject:container];
            }
            [root addSublayer:placed[0]];
            [root addSublayer:groupSolid(CGRectMake(40, 16, 16, 16), IPRGreen)];
            [root addSublayer:placed[1]];
            IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
            [harness.renderer _setRecordsFrameMetrics:YES];
            IPRTestOutput *out = [harness render];
            IPRAssertPixel(out, 16, 24, IPRBlue, .01f);
            IPRAssertPixel(out, 48, 24, allows == 3 ? IPRBlue : IPRGreen, .01f);
        }
    }
}

// A member inside a filtered group draws into that group's texture but captures from the frame: it
// reads the snapshot taken at the first member, not the frame as it is when the group executes.
- (void)testMemberInAFilteredGroupReadsTheSnapshot {
    IPR_REQUIRE_METAL();
    for (NSString *name : @[@"", @"g"]) {
        NSString *group = name.length ? name : nil;
        IPRLayer *root = groupRoot();
        [root addSublayer:groupMember(CGRectMake(0, 0, 32, 64), group)];
        [root addSublayer:groupSolid(CGRectMake(40, 16, 16, 16), IPRGreen)];
        IPRLayer *container = [IPRLayer new];
        container.frame = CGRectMake(32, 0, 32, 64);
        container.filters = @[[IPRIdentityFilter new]];
        [container addSublayer:groupMember(CGRectMake(0, 0, 32, 64), group)];
        [root addSublayer:container];
        IPRAssertPixel([self _render:root], 48, 24, group ? IPRRed : IPRGreen, .01f);
    }
}

// An isolated container is its own target: its member starts that target's own capture, which
// holds only the container's earlier draws.
- (void)testIsolatedTargetStartsItsOwnCapture {
    IPR_REQUIRE_METAL();
    IPRLayer *root = groupRoot();
    [root addSublayer:groupMember(CGRectMake(0, 0, 32, 64), @"g")];
    IPRLayer *container = [IPRLayer new];
    container.frame = CGRectMake(32, 0, 32, 64);
    container.isolatesCompositing = YES;
    [container addSublayer:groupSolid(CGRectMake(8, 16, 16, 16), IPRGreen)];
    [container addSublayer:groupMember(CGRectMake(0, 0, 32, 64), @"g", @[redToBlue()])];
    [root addSublayer:container];
    IPRTestOutput *out = [self _render:root];
    // The member's capture holds the container's green (unchanged by the filter) and transparency
    // elsewhere, drawn over the root's red.
    IPRAssertPixel(out, 48, 24, IPRGreen, .01f);
    IPRAssertPixel(out, 36, 4, IPRRed, .01f);
}

// Grouped members share one capture: the group is captured once, at its first member, and the
// later members draw up from its buffer without ending the destination's pass. (Grouped and
// ungrouped frames differ where a member's blur reaches its own buffer's edge.)
- (void)testGroupIsCapturedOnceWithFewerPasses {
    IPR_REQUIRE_METAL();
    uint64_t passes[2];
    uint64_t captures[2];
    for (int grouped = 0; grouped < 2; ++grouped) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 128, 64);
        CGImageRef image = IPRCreateTestImage(128, 64, IPRTestImageChecker, 4);
        root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        CGImageRelease(image);
        for (int index = 0; index < 4; ++index) {
            IPRBlurFilter *blur = [IPRBlurFilter new];
            blur.radius = 1;
            [root addSublayer:groupMember(CGRectMake(4 + index * 32, 8, 20, 48), grouped ? @"g" : nil, @[blur])];
        }
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
        harness.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
        [harness.renderer _setRecordsFrameMetrics:YES];
        [harness render];
        passes[grouped] = [harness.renderer _lastFrameMetrics].compositePasses;
        captures[grouped] = [harness.renderer _lastFrameMetrics].backdropCaptures;
    }
    XCTAssertEqual(captures[0], 4u);
    XCTAssertEqual(captures[1], 1u);
    XCTAssertEqual(passes[0], 2u);
    XCTAssertEqual(passes[1], 2u);
}

// Members whose reads overlap each other's writes: ungrouped, each waits for the one before it;
// grouped, they read one capture and share a composite pass.
- (void)testOverlappingReadsShareACompositePass {
    IPR_REQUIRE_METAL();
    uint64_t passes[2];
    for (int grouped = 0; grouped < 2; ++grouped) {
        IPRLayer *root = groupRoot();
        root.frame = CGRectMake(0, 0, 128, 64);
        for (int index = 0; index < 4; ++index) {
            IPRBlurFilter *blur = [IPRBlurFilter new];
            blur.radius = 4;
            [root addSublayer:groupMember(CGRectMake(4 + index * 30, 8, 24, 48), grouped ? @"g" : nil, @[blur])];
        }
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
        [harness.renderer _setRecordsFrameMetrics:YES];
        [harness render];
        passes[grouped] = [harness.renderer _lastFrameMetrics].compositePasses;
    }
    XCTAssertGreaterThanOrEqual(passes[0], 4u);
    XCTAssertLessThanOrEqual(passes[1], 2u);
}

// Glass members of one group blur the union of their captures once: one capture instead of four, and
// the same interior as each member blurring its own capture (disjoint members read the same pixels).
- (void)testGlassMembersShareOneBlurOverTheUnion {
    IPR_REQUIRE_METAL();
    NSData *pixels[2];
    uint64_t captures[2];
    for (int grouped = 0; grouped < 2; ++grouped) {
        IPRLayer *root = [IPRLayer new];
        root.frame = CGRectMake(0, 0, 256, 96);
        CGImageRef image = IPRCreateTestImage(256, 96, IPRTestImageChecker, 6);
        root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        CGImageRelease(image);
        for (int index = 0; index < 4; ++index) {
            IPRBackdropLayer *panel = groupMember(CGRectMake(8 + index * 62, 16, 54, 64), grouped ? @"glass" : nil);
            IPRSDFLayer *shape = [IPRSDFLayer new];
            shape.effect = [IPRSDFOutputEffect new];
            [shape addSublayer:IPRMakeSDFElement(CGRectMake(4, 4, 46, 56), 10, IPRCornerCurveCircular)];
            shape.frame = panel.bounds;
            [panel addSublayer:shape];
            IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
            glass.shape = shape;
            auto blur = glass.blur;
            blur.radius = 3;
            blur.widths = (IPRBlurWidths){1, 1, 1, 1};
            glass.blur = blur;
            panel.filters = @[glass];
            [root addSublayer:panel];
        }
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
        harness.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
        [harness.renderer _setRecordsFrameMetrics:YES];
        [harness render];
        captures[grouped] = [harness.renderer _lastFrameMetrics].backdropCaptures;
        pixels[grouped] = [[harness.output readback] copy];
    }
    XCTAssertEqual(captures[0], 4u * captures[1]);
    XCTAssertGreaterThan(captures[1], 0u);
    const auto *ungrouped = static_cast<const uint16_t *>(pixels[0].bytes);
    const auto *grouped = static_cast<const uint16_t *>(pixels[1].bytes);
    float largest = 0;
    for (NSUInteger index = 0; index < pixels[0].length / sizeof(uint16_t); ++index) {
        largest = std::max(largest, std::fabs((float)ungrouped[index] - (float)grouped[index]) / 65535.0f);
    }
    XCTAssertLessThanOrEqual(largest, 0.01f);
}

// A backdrop with nothing of the target under it (here, below the target's bottom edge) encodes
// nothing, so the layers on either side of it share the target's encoder.
- (void)testEmptyBackdropKeepsTheTargetEncoderOpen {
    IPR_REQUIRE_METAL();
    IPRTextureReadback *images[2];
    ipr::FrameMetrics metrics[2];
    for (int withBackdrop = 0; withBackdrop < 2; ++withBackdrop) {
        IPRLayer *root = groupRoot();
        [root addSublayer:groupSolid(CGRectMake(4, 4, 20, 20), IPRGreen)];
        if (withBackdrop) {
            [root addSublayer:groupMember(CGRectMake(8, 80, 40, 20), nil, @[redToBlue()])];
        }
        [root addSublayer:groupSolid(CGRectMake(30, 30, 20, 20), IPRBlue)];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
        [harness.renderer _setRecordsFrameMetrics:YES];
        id<MTLTexture> texture = [harness render].texture;
        metrics[withBackdrop] = [harness.renderer _lastFrameMetrics];
        images[withBackdrop] = [[IPRTextureReadback alloc] initWithTexture:texture device:harness.device];
    }
    const auto raw = ipr::testing::compareRaw(images[1].imageView, images[0].imageView);
    XCTAssertTrue(raw.equal(), @"%zu differing pixels, first at (%zu, %zu)", raw.differingPixels, raw.firstX, raw.firstY);
    XCTAssertEqual(metrics[1].renderEncoders, metrics[0].renderEncoders);
    XCTAssertEqual(metrics[1].passDescriptors, metrics[0].passDescriptors);
}

// A backdrop inside an offscreen group (here the opacity of a group whose children overlap) reads
// the destination and the group's earlier draws from an accumulated capture that holds only the
// region it reads, not the whole target, and sees both.
- (void)testBackdropInsideAnOpacityGroupAccumulatesOnlyTheRegionItReads {
    IPR_REQUIRE_METAL();
    IPRLayer *root = groupSolid(CGRectMake(0, 0, 256, 192), IPRRed);
    IPRLayer *container = [IPRLayer new];
    container.frame = CGRectMake(40, 40, 120, 80);
    container.opacity = 0.5;
    [container addSublayer:groupSolid(CGRectMake(0, 0, 60, 40), IPRGreen)];
    [container addSublayer:groupSolid(CGRectMake(40, 20, 60, 40), IPRGreen)];
    [container addSublayer:groupMember(CGRectMake(60, 45, 50, 30), nil, @[redToBlue()])];
    [root addSublayer:container];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness.renderer _setRecordsPasses:YES];
    IPRTestOutput *out = [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertGreaterThanOrEqual(metrics.accumulatedCaptures, 1u);
    // No backdrop pass holds more than the backdrop's region and its guard: 100 x 60 pixels at 2x
    // against 512 x 384 for the whole target.
    size_t backdropPasses = 0;
    for (const auto &pass : metrics.passes) {
        if (pass.kind == ipr::EncoderKind::render && pass.reason == ipr::RenderPassReason::backdrop) {
            ++backdropPasses;
            XCTAssertLessThanOrEqual((size_t)pass.validWidth * pass.validHeight, (size_t)(512 * 384) / 16);
        }
    }
    XCTAssertGreaterThan(backdropPasses, 0u);
    // Over the second green square the backdrop sees the group's earlier draw and leaves it green;
    // beyond it, it sees the destination's red and turns it blue; the group composites at half.
    XCTAssertTrue(IPRPixelEquals([out pixelAtX:(40 + 70) * 2 y:(40 + 50) * 2], simd_make_float4(0.5, 0.5, 0, 1), 0.01));
    XCTAssertTrue(IPRPixelEquals([out pixelAtX:(40 + 105) * 2 y:(40 + 70) * 2], simd_make_float4(0.5, 0, 0.5, 1), 0.01));
}

/// A projected container (a rotation) holding a blurred backdrop, inside an opacity group: the
/// projection reads the accumulator over its children's capture bounds, mapped through its matrix, and the
/// backdrop captures from it. Beyond the blur's reach from the buffer's edges (2.8 σ = 16.8 points) the
/// blurred and halved backdrop over a uniform destination is uniform: half red at half opacity over red,
/// 0.75 red. Nearer its edges the blur clears beyond the buffer.
- (void)testProjectedBlurInsideAnOpacityGroupReadsTheAccumulator {
    IPR_REQUIRE_METAL();
    IPRLayer *root = groupSolid(CGRectMake(0, 0, 256, 192), IPRRed);
    IPRLayer *container = [IPRLayer new];
    container.frame = CGRectMake(28, 20, 200, 150);
    container.opacity = 0.5;
    // Two overlapping squares far from the backdrop's reach make the opacity a group opacity.
    [container addSublayer:groupSolid(CGRectMake(180, 130, 10, 10), IPRGreen)];
    [container addSublayer:groupSolid(CGRectMake(185, 135, 10, 10), IPRGreen)];
    IPRLayer *rotated = [IPRLayer new];
    rotated.frame = CGRectMake(30, 20, 100, 80);
    rotated.transform = CATransform3DMakeRotation(10 * M_PI / 180, 0, 0, 1);
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 6;
    IPRColorMatrixFilter *halving = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5;
    halving.colorMatrix = matrix;
    [rotated addSublayer:groupMember(CGRectMake(0, 0, 100, 80), nil, @[ blur, halving ])];
    [container addSublayer:rotated];
    [root addSublayer:container];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    IPRTestOutput *out = [harness render];
    XCTAssertGreaterThanOrEqual([harness.renderer _lastFrameMetrics].accumulatedCaptures, 1u);
    XCTAssertGreaterThanOrEqual([harness.renderer _lastFrameMetrics].projectionPasses, 1u);
    // Points 20 pt or more inside the rotated backdrop's edges, in window points: the rotated layer's centre
    // is (108, 80).
    const double angle = 10 * M_PI / 180;
    const double local[][2] = {{0, 0}, {-28, 0}, {28, 0}, {0, -18}, {0, 18}, {-26, -16}, {26, 16}};
    for (const auto &point : local) {
        const double x = 108 + point[0] * std::cos(angle) - point[1] * std::sin(angle);
        const double y = 80 + point[0] * std::sin(angle) + point[1] * std::cos(angle);
        const simd_float4 pixel = [out pixelAtX:(NSUInteger)std::lround(x * 2) y:(NSUInteger)std::lround(y * 2)];
        XCTAssertTrue(IPRPixelEquals(pixel, simd_make_float4(0.75, 0, 0, 1), 0.02), @"(%.1f, %.1f): %.3f %.3f %.3f %.3f", x, y,
            pixel.x, pixel.y, pixel.z, pixel.w);
    }
}

/// Two sibling offscreen parents of equal size, each holding an opacity group with a member of
/// the same backdrop group: each member reads the capture of its own parent's list, over its own
/// destination (red on the left, blue on the right), never the other parent's, even when the
/// second parent's accumulator is the first one's texture back from the pool.
- (void)testSameNamedMembersInSiblingParentsReadTheirOwnCaptures {
    IPR_REQUIRE_METAL();
    IPRLayer *root = groupSolid(CGRectMake(0, 0, 256, 192), IPRRed);
    [root addSublayer:groupSolid(CGRectMake(128, 0, 128, 192), IPRBlue)];
    const auto parent = [&](CGFloat x) {
        IPRLayer *outer = [IPRLayer new];
        outer.frame = CGRectMake(x, 40, 96, 96);
        outer.opacity = 0.75;
        IPRLayer *inner = [IPRLayer new];
        inner.frame = CGRectMake(8, 8, 80, 80);
        inner.opacity = 0.75;
        IPRColorMatrixFilter *identity = [IPRColorMatrixFilter new];
        identity.colorMatrix = IPRColorMatrixIdentity;
        [inner addSublayer:groupMember(CGRectMake(10, 10, 40, 40), @"shared", @[ identity ])];
        // Overlapping squares away from the member make both opacities group opacities.
        [inner addSublayer:groupSolid(CGRectMake(60, 60, 10, 10), IPRGreen)];
        [inner addSublayer:groupSolid(CGRectMake(65, 65, 10, 10), IPRGreen)];
        [outer addSublayer:inner];
        [outer addSublayer:groupSolid(CGRectMake(84, 84, 6, 6), IPRGreen)];
        [outer addSublayer:groupSolid(CGRectMake(87, 87, 6, 6), IPRGreen)];
        return outer;
    };
    [root addSublayer:parent(16)];
    [root addSublayer:parent(144)];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    IPRTestOutput *out = [harness render];
    // Each member shows the destination beneath it, so each parent shows its own side's color.
    const simd_float4 left = [out pixelAtX:54 * 2 y:78 * 2];
    const simd_float4 right = [out pixelAtX:182 * 2 y:78 * 2];
    XCTAssertTrue(IPRPixelEquals(left, IPRRed, 0.02), @"left: %.3f %.3f %.3f", left.x, left.y, left.z);
    XCTAssertTrue(IPRPixelEquals(right, IPRBlue, 0.02), @"right: %.3f %.3f %.3f", right.x, right.y, right.z);
}

/// A glass member of `name` over `frame`: its shape an SDF rounded rectangle, its glass blurred by 3.
static IPRBackdropLayer *glassMember(CGRect frame, NSString *name) {
    IPRBackdropLayer *panel = groupMember(frame, name);
    IPRSDFLayer *shape = [IPRSDFLayer new];
    shape.effect = [IPRSDFOutputEffect new];
    [shape addSublayer:IPRMakeSDFElement(CGRectInset(panel.bounds, 4, 4), 10, IPRCornerCurveCircular)];
    shape.frame = panel.bounds;
    [panel addSublayer:shape];
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    glass.shape = shape;
    auto blur = glass.blur;
    blur.radius = 3;
    blur.widths = (IPRBlurWidths){1, 1, 1, 1};
    glass.blur = blur;
    panel.filters = @[ glass ];
    return panel;
}

static IPRLayer *checkerRoot(CGSize size) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, size.width, size.height);
    CGImageRef image = IPRCreateTestImage((size_t)size.width, (size_t)size.height, IPRTestImageChecker, 6);
    root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    CGImageRelease(image);
    return root;
}

- (void)testSharedCaptureKeepsForegroundDamageLocal {
    IPR_REQUIRE_METAL();
    IPRLayer *root = checkerRoot(CGSizeMake(320, 96));
    IPRLayer *source = groupSolid(CGRectMake(20, 20, 18, 18), IPRGreen);
    [root addSublayer:source];
    IPRBackdropLayer *first = groupMember(CGRectMake(8, 8, 80, 72), @"material", @[ redToBlue() ]);
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 3;
    IPRBackdropLayer *last = groupMember(CGRectMake(232, 8, 80, 72), @"material", @[ blur ]);
    IPRLayer *foreground = groupSolid(CGRectMake(24, 24, 10, 10), IPRRed);
    [root addSublayer:first];
    [root addSublayer:foreground];
    [root addSublayer:last];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    harness.renderer.waitsForCompletion = YES;
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];

    foreground.frame = CGRectMake(26, 24, 10, 10);
    [harness.renderer renderIfNeeded];
    const auto local = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(local.backdropCaptures, 0u);
    XCTAssertLessThan(local.damageDrawnPixels, 80u * 72u);
    NSData *incremental = [[harness.output readback] copy];
    [harness render];
    XCTAssertEqualObjects(incremental, [harness.output readback]);

    foreground.opacity = 0;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].backdropCaptures, 0u);
    NSData *hidden = [[harness.output readback] copy];
    [harness render];
    XCTAssertEqualObjects(hidden, [harness.output readback]);

    source.frame = CGRectMake(240, 20, 18, 18);
    [harness.renderer renderIfNeeded];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].backdropCaptures, 1u);
    NSData *moved = [[harness.output readback] copy];
    [harness render];
    XCTAssertEqualObjects(moved, [harness.output readback]);
}

- (void)testSharedMaterialReusesOnlyMembersOutsideTheCaptureWrite {
    IPR_REQUIRE_METAL();
    IPRLayer *root = checkerRoot(CGSizeMake(352, 96));
    IPRLayer *patch = groupSolid(CGRectMake(25, 26, 20, 18), IPRGreen);
    [root addSublayer:patch];
    NSMutableArray<IPRLuminanceCurveMapFilter *> *curves = [NSMutableArray array];
    for (NSUInteger i = 0; i < 3; ++i) {
        IPRLuminanceCurveMapFilter *curve = [IPRLuminanceCurveMapFilter new];
        curve.values = @[@0.1, @0.3, @0.6, @0.95];
        curve.amount = 0.3 + 0.2 * i;
        [curves addObject:curve];
        IPRBlurFilter *blur = [IPRBlurFilter new];
        blur.radius = 4;
        IPRBackdropLayer *member = groupMember(CGRectMake(8 + i * 120, 8, 80, 72), @"material", @[curve, redToBlue(), blur]);
        member.scale = 0.25;
        member.clipToBounds = YES;
        [root addSublayer:member];
    }
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    harness.renderer.waitsForCompletion = YES;
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    const auto fullApplications = [harness.renderer _lastFrameMetrics].filterApplications;
    for (NSUInteger step = 0; step < 5; ++step) {
        patch.frame = CGRectMake(26 + step * 2, 26, 20, 18);
        [harness.renderer renderIfNeeded];
    }
    const auto local = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(local.partialBackdropCaptures, 1u);
    XCTAssertLessThan(local.filterApplications, fullApplications);
    NSData *output = [[harness.output readback] copy];
    [harness render];
    XCTAssertEqualObjects(output, [harness.output readback]);
    for (NSUInteger step = 0; step < 4; ++step) {
        patch.frame = CGRectMake(30 + step * 2, 26, 20, 18);
        [harness.renderer renderIfNeeded];
    }
    curves.lastObject.amount = 0.1;
    [harness.renderer renderIfNeeded];
    NSData *edited = [[harness.output readback] copy];
    [harness render];
    XCTAssertEqualObjects(edited, [harness.output readback]);
    patch.frame = CGRectMake(252, 30, 20, 18);
    [harness.renderer renderIfNeeded];
    NSData *moved = [[harness.output readback] copy];
    [harness render];
    XCTAssertEqualObjects(moved, [harness.output readback]);
}

- (void)testGlassGroupCopiesAndChainsInOneComputeEncoderAndReleasesItsTextures {
    IPR_REQUIRE_METAL();
    IPRLayer *root = checkerRoot(CGSizeMake(256, 96));
    for (int index = 0; index < 2; ++index) {
        [root addSublayer:glassMember(CGRectMake(8 + index * 124, 16, 116, 64), @"glass")];
    }
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    harness.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness.renderer _setRecordsPasses:YES];
    [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.backdropCaptures, 1u);
    XCTAssertEqual(metrics.computeEncoders, 1u);
    size_t computePasses = 0;
    for (const auto &pass : metrics.passes) {
        computePasses += pass.kind == ipr::EncoderKind::compute ? 1 : 0;
    }
    XCTAssertEqual(computePasses, 1u);
    XCTAssertEqual([harness.renderer _cppRenderer].backdropBufferTextureCount(), 2u, @"the capture and its chain are kept");
}

// The capture surface returns to the pool once the group's merged filters replace the buffer's
// output: a second group of the same size takes it instead of allocating a surface of its own.
// Each group keeps only its filtered output past the frame.
- (void)testCaptureSurfaceReturnsToThePoolAfterTheMergedFilters {
    IPR_REQUIRE_METAL();
    uint64_t allocations[2];
    for (int groups = 1; groups <= 2; ++groups) {
        IPRLayer *root = checkerRoot(CGSizeMake(128, 64));
        for (int index = 0; index < groups; ++index) {
            [root addSublayer:groupMember(
                                  CGRectMake(4 + index * 64, 8, 56, 48),
                                  [NSString stringWithFormat:@"g%d", index],
                                  @[ redToBlue() ]
                              )];
        }
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
        harness.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
        [harness.renderer _setRecordsFrameMetrics:YES];
        [harness render];
        const auto metrics = [harness.renderer _lastFrameMetrics];
        XCTAssertEqual(metrics.backdropCaptures, (uint64_t)groups);
        allocations[groups - 1] = metrics.poolAllocations;
        XCTAssertEqual([harness.renderer _cppRenderer].backdropBufferTextureCount(), (size_t)groups);
    }
    // The second group allocates its filters' output alone.
    XCTAssertEqual(allocations[1], allocations[0] + 1);
}

// A throttled group (`updateRate`) keeps its textures out of the pool past the frame. Due again
// (here every frame: the rate is shorter than a frame), its recapture returns them to the pool,
// which serves the new capture without allocating, and the pixels stay the same.
- (void)testThrottledGroupReturnsItsTexturesWhenItRecaptures {
    IPR_REQUIRE_METAL();
    IPRLayer *root = checkerRoot(CGSizeMake(128, 64));
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 1;
    IPRBackdropLayer *member = groupMember(CGRectMake(4, 8, 120, 48), @"g", @[ blur ]);
    member.updateRate = 0.001;
    [root addSublayer:member];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    harness.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
    [harness.renderer _setRecordsFrameMetrics:YES];
    auto &renderer = [harness.renderer _cppRenderer];
    NSData *pixels[3];
    ipr::FrameMetrics metrics[3];
    size_t held[3];
    for (int frame = 0; frame < 3; ++frame) {
        // Past the rate on the backdrop update's clock.
        [NSThread sleepForTimeInterval:0.005];
        [harness render];
        metrics[frame] = [harness.renderer _lastFrameMetrics];
        pixels[frame] = [[harness.output readback] copy];
        held[frame] = renderer.backdropBufferTextureCount();
        XCTAssertEqual(metrics[frame].backdropCaptures, 1u, @"frame %d", frame);
    }
    XCTAssertGreaterThan(held[0], 0u);
    XCTAssertEqual(held[1], held[0]);
    XCTAssertEqual(held[2], held[0]);
    XCTAssertEqual(metrics[1].poolAllocations, 0u);
    XCTAssertEqual(metrics[2].poolAllocations, 0u);
    XCTAssertEqualObjects(pixels[1], pixels[0]);
    XCTAssertEqualObjects(pixels[2], pixels[0]);
}

// A group no damage reaches keeps its retained backdrop buffer: a
// frame that changes only a layer beneath the scene away from the glass captures nothing and draws
// the kept capture and chain, byte for byte what a fresh capture draws. A change beneath the glass
// captures it again; a renderer-wide redraw request captures every group.
- (void)testUndamagedGroupDrawsItsRetainedBuffer {
    IPR_REQUIRE_METAL();
    IPRLayer *root = checkerRoot(CGSizeMake(256, 96));
    IPRLayer *mover = [IPRLayer new];
    mover.frame = CGRectMake(200, 30, 12, 12);
    mover.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(12, 12) color:IPRGreen];
    [root addSublayer:mover];
    [root addSublayer:glassMember(CGRectMake(8, 16, 116, 64), @"glass")];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    harness.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
    harness.renderer.waitsForCompletion = YES;
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].backdropCaptures, 1u);
    // The layer moves away from the glass: its damage reaches no group.
    mover.frame = CGRectMake(214, 30, 12, 12);
    [harness.renderer renderIfNeeded];
    auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertFalse(metrics.fullDamage);
    XCTAssertGreaterThan(metrics.damageRects, 0u);
    XCTAssertEqual(metrics.backdropCaptures, 0u, @"an undamaged group draws its kept buffer");
    // The frame redraws only its damage, away from the glass: the member is culled and nothing of it is
    // drawn.
    XCTAssertEqual(metrics.earlyRetainedGroups, 0u);
    XCTAssertGreaterThan(metrics.culledLayers, 0u);
    XCTAssertLessThan(metrics.damageDrawnPixels, 512u * 192u);
    const uint64_t retainedEncoders = metrics.renderEncoders;
    NSData *retained = [[harness.output readback] copy];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].backdropCaptures, 1u, @"a redraw request captures every group");
    XCTAssertEqual([harness.renderer _lastFrameMetrics].earlyRetainedGroups, 0u);
    XCTAssertLessThan(retainedEncoders, [harness.renderer _lastFrameMetrics].renderEncoders,
        @"a capture ends the root's pass; a kept buffer does not");
    XCTAssertEqualObjects(retained, [harness.output readback], @"the kept buffer draws what a fresh capture draws");
    // The layer moves under the glass: the group captures again.
    mover.frame = CGRectMake(60, 30, 12, 12);
    [harness.renderer renderIfNeeded];
    metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertFalse(metrics.fullDamage);
    XCTAssertEqual(metrics.backdropCaptures, 1u, @"damage beneath the glass captures it again");
    NSData *recaptured = [[harness.output readback] copy];
    [harness render];
    XCTAssertEqualObjects(recaptured, [harness.output readback]);
}

@end
