//
//  Created by ktiays on 2026/10/2.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRColorMatrixFilter.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRVibrantColorMatrixFilter.h"
#include "Metal/LayerRenderer.h"
#include "Support/ImageComparison.h"

/// The renderer-owned frame target: drawn into when the
/// root contains a backdrop and the drawable cannot be sampled, at the drawable's exact size and
/// format, kept across frames outside the texture pool, recreated on resize and after a failed
/// frame, and dropped with the transient resources.
@interface IPRFrameTargetTests : XCTestCase
@end

@implementation IPRFrameTargetTests

static IPRLayer *solid(CGRect frame, simd_float4 color) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

/// A root with a backdrop over a solid fill; `points` at `scale` sets the drawable size.
static IPRLayer *backdropScene(CGSize points) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, points.width, points.height);
    [root addSublayer:solid(root.frame, IPRGreen)];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(8, 8, 32, 32);
    backdrop.filters = @[ [IPRIdentityFilter new] ];
    [root addSublayer:backdrop];
    return root;
}

static IPRTestHarness *frameTargetHarness(IPRLayer *root, CGFloat scale) {
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:scale];
    harness.output.textureUsage = MTLTextureUsageRenderTarget;
    [harness.renderer _setRecordsFrameMetrics:YES];
    return harness;
}

// 1206 × 2622 is not a pool bucket size (the pool rounds it up to 1280 × 2816): the frame target
// has the drawable's size and format, its final passes cover exactly that extent, and the next
// frame draws into the same texture without allocating.
- (void)testFrameTargetHasTheDrawableSizeAndPersistsAcrossFrames {
    IPR_REQUIRE_METAL();
    IPRTestHarness *harness = frameTargetHarness(backdropScene(CGSizeMake(402, 874)), 3);
    auto &renderer = [harness.renderer _cppRenderer];
    IPRTestOutput *output = [harness render];
    id<MTLTexture> target = renderer.frameTarget();
    XCTAssertNotNil(target);
    XCTAssertEqual(target.width, 1206u);
    XCTAssertEqual(target.height, 2622u);
    XCTAssertEqual(target.pixelFormat, output.texture.pixelFormat);
    const auto first = [harness.renderer _lastFrameMetrics];
    const auto &final = first.reasons[static_cast<size_t>(ipr::RenderPassReason::final)];
    XCTAssertGreaterThan(final.passes, 0u);
    XCTAssertEqual(final.allocatedPixels, final.validPixels, @"the final passes cover no padding");
    IPRAssertPixel(output, 600, 1300, IPRGreen, .01f);

    [harness render];
    XCTAssertEqual(renderer.frameTarget(), target, @"the target survives across frames");
    const auto second = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(second.textureAllocations, 0u, @"a steady frame allocates nothing");
    XCTAssertGreaterThan(second.reasons[static_cast<size_t>(ipr::RenderPassReason::final)].surfaces, 0u,
        @"the frame target still counts as the frame's surface");
}

- (void)testFrameTargetIsRecreatedOnResizeAndAfterAFailedFrame {
    IPR_REQUIRE_METAL();
    IPRLayer *root = backdropScene(CGSizeMake(64, 48));
    IPRTestHarness *harness = frameTargetHarness(root, 2);
    auto &renderer = [harness.renderer _cppRenderer];
    [harness render];
    id<MTLTexture> first = renderer.frameTarget();
    XCTAssertEqual(first.width, 128u);
    XCTAssertEqual(first.height, 96u);

    root.frame = CGRectMake(0, 0, 80, 40);
    [harness render];
    id<MTLTexture> resized = renderer.frameTarget();
    XCTAssertNotEqual(resized, first);
    XCTAssertEqual(resized.width, 160u);
    XCTAssertEqual(resized.height, 80u);

    // A frame that failed on the GPU invalidates the target with the caches.
    id<MTLCommandQueue> queue = [harness.device newCommandQueue];
    id<MTLCommandBuffer> placeholder = [queue commandBuffer];
    auto pending = renderer.frameSubmissions()->beginSubmission(placeholder);
    renderer.frameSubmissions()->recordCompletion(pending.submission(), false, CACurrentMediaTime(), 0, 0);
    pending.commit();
    [placeholder waitUntilCompleted];
    [harness.renderer processCompletedFrames];
    XCTAssertNil(renderer.frameTarget());
    IPRTestOutput *output = [harness render];
    XCTAssertNotNil(renderer.frameTarget());
    XCTAssertNotEqual(renderer.frameTarget(), resized);
    IPRAssertPixel(output, 80, 40, IPRGreen, .01f);

    renderer.releaseTransientResources();
    XCTAssertNil(renderer.frameTarget(), @"memory pressure drops the target with the pool");
}

// A projected group captures the frame target through coordinates normalized by its texture
// size (`drawDeferredProjection`), and a backdrop under a scaled container captures it directly
// over its mapped rect. With the exact-size target both equal a
// sampleable drawable's at a size the pool would pad (300 × 210, padded to 320 × 224), so the
// full-frame path matches drawing directly byte for byte.
- (void)testProjectedCaptureOfTheFrameTargetMatchesDirectDrawingAtANonBucketSize {
    IPR_REQUIRE_METAL();
    // A slightly rotated container is projected; a slightly magnified one draws its backdrop
    // under its context mapping.
    for (const bool projected : {true, false}) {
        IPRTextureReadback *readbacks[2];
        for (int sampleable = 0; sampleable < 2; ++sampleable) {
            IPRLayer *root = [IPRLayer new];
            root.frame = CGRectMake(0, 0, 100, 70);
            CGImageRef image = IPRCreateTestImage(300, 210, IPRTestImageGradient);
            root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
            CGImageRelease(image);
            IPRLayer *container = [IPRLayer new];
            container.frame = CGRectMake(10, 10, 80, 50);
            container.transform = projected ? CATransform3DMakeRotation(0.01, 0, 0, 1) : CATransform3DMakeScale(1.015, 1.015, 1);
            [root addSublayer:container];
            IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
            backdrop.frame = CGRectMake(8, 8, 64, 34);
            if (projected) {
                backdrop.filters = @[ [IPRIdentityFilter new] ];
            } else {
                // A per-pixel filter keeps the backdrop on the target's grid under the scale.
                IPRColorMatrixFilter *halve = [IPRColorMatrixFilter new];
                IPRColorMatrix matrix = IPRColorMatrixIdentity;
                matrix.m11 = matrix.m22 = matrix.m33 = 0.5;
                halve.colorMatrix = matrix;
                backdrop.filters = @[ halve ];
            }
            [container addSublayer:backdrop];
            IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:3];
            if (!sampleable) {
                harness.output.textureUsage = MTLTextureUsageRenderTarget;
            }
            [harness.renderer _setRecordsFrameMetrics:YES];
            id<MTLTexture> texture = [harness render].texture;
            const auto metrics = [harness.renderer _lastFrameMetrics];
            const auto projectionPasses = metrics.reasons[static_cast<size_t>(ipr::RenderPassReason::projection)].passes;
            if (projected) {
                XCTAssertGreaterThan(projectionPasses, 0u, @"the rotated container is drawn as a projected group");
            } else {
                XCTAssertEqual(projectionPasses, 0u, @"the scaled container's backdrop captures the target directly");
            }
            // Every frame is drawn into the retained frame target.
            XCTAssertNotNil([harness.renderer _cppRenderer].frameTarget());
            readbacks[sampleable] = [[IPRTextureReadback alloc] initWithTexture:texture device:harness.device];
        }
        const auto display = ipr::testing::compareDisplaySpace(readbacks[0].imageView, readbacks[1].imageView);
        XCTAssertTrue(display.withinGate(), @"max %d levels, p99.9 %d", display.worst().maxLevels,
            display.worst().p999Levels);
        const auto raw = ipr::testing::compareRaw(readbacks[0].imageView, readbacks[1].imageView);
        XCTAssertTrue(raw.equal(), @"%zu pixels differ from drawing directly", raw.differingPixels);
    }
}

// The automatic pool budget is the renderer's envelope for surfaces it keeps between uses; the
// frame target, kept outside the pool, counts against it, so moving the frame-size surface out of
// the pool does not let the pool keep that much more. An explicit budget
// is the pool's alone. The envelope is six full-drawable surfaces in the frame's intermediate
// format: 4 bytes per pixel for these BGRA8 outputs (`ipr::intermediatePixelFormat`).
- (void)testFrameTargetCountsAgainstTheAutomaticPoolBudget {
    IPR_REQUIRE_METAL();
    IPRTestHarness *harness = frameTargetHarness(backdropScene(CGSizeMake(402, 874)), 3);
    auto &renderer = [harness.renderer _cppRenderer];
    const uint64_t envelope = 6 * 1206ull * 2622ull * 4;
    [harness render];
    [harness render];
    XCTAssertNotNil(renderer.frameTarget());
    // The retained backdrop buffers, kept outside the pool between frames, count against it too.
    XCTAssertGreaterThan(renderer.backdropBufferBytes(), 0u);
    XCTAssertEqual(renderer.texturePoolBudget(), envelope - renderer.frameTarget().allocatedSize - renderer.backdropBufferBytes());

    renderer.setTexturePoolBudget(150000000);
    [harness render];
    XCTAssertEqual(renderer.texturePoolBudget(), 150000000u, @"an override is the pool's budget");

    IPRTestHarness *direct = [IPRTestHarness harnessWithLayer:backdropScene(CGSizeMake(402, 874)) renderScale:3];
    [direct render];
    XCTAssertEqual([direct.renderer _cppRenderer].texturePoolBudget(), envelope, @"no owned surface, no deduction");
}

// A root-list vibrancy group composites in place into the frame target at a size the pool
// would pad (300 × 210, padded to 320 × 224): the exact target makes the capture's size equal the
// texture's, which the in-place test requires (with a padded pool texture the
// group would be materialized). A framebuffer-only drawable cannot be read back on the Mac; a
// render-target-only output takes the same frame-target path. The in-place result matches the
// materialized one (the same group with an identity filter after it) within the display-space gate.
- (void)testVibrancyGroupCompositesInPlaceIntoTheFrameTarget {
    IPR_REQUIRE_METAL();
    if (![MTLCreateSystemDefaultDevice() supportsFamily:MTLGPUFamilyApple2]) {
        XCTSkip(@"In-place composition needs programmable blending");
    }
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 100, 70);
    CGImageRef image = IPRCreateTestImage(300, 210, IPRTestImageChecker, 3);
    root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    CGImageRelease(image);
    IPRBackdropLayer *panel = [IPRBackdropLayer new];
    panel.frame = CGRectMake(10, 8, 64, 48);
    // In place only when the layer allows it and every filter is one-to-one.
    panel.allowsInPlaceFiltering = YES;
    [root addSublayer:panel];
    IPRVibrantColorMatrixFilter *filter = [IPRVibrantColorMatrixFilter new];
    auto matrix = filter.colorMatrix;
    matrix.m11 = 1.3;
    matrix.m25 = .1;
    filter.colorMatrix = matrix;
    IPRTestHarness *harness = frameTargetHarness(root, 3);
    // Materialized: a second filter, not one-to-one, keeps the group out of in-place composition.
    panel.filters = @[filter, [IPRIdentityFilter new]];
    for (int frame = 0; frame < 4; ++frame) {
        [harness render];
    }
    IPRTextureReadback *materialized = [[IPRTextureReadback alloc] initWithTexture:harness.output.texture device:harness.device];
    const auto before = [harness.renderer _lastFrameMetrics];
    panel.filters = @[filter];
    [harness render];
    IPRTextureReadback *inPlace = [[IPRTextureReadback alloc] initWithTexture:harness.output.texture device:harness.device];
    const auto after = [harness.renderer _lastFrameMetrics];
    XCTAssertNotNil([harness.renderer _cppRenderer].frameTarget());
    XCTAssertGreaterThan(before.poolAcquisitions, after.poolAcquisitions, @"in place, no buffer or output surface is acquired");
    const auto display = ipr::testing::compareDisplaySpace(inPlace.imageView, materialized.imageView);
    XCTAssertTrue(display.withinGate(), @"max %d levels, p99.9 %d", display.worst().maxLevels, display.worst().p999Levels);
}

// A sampleable drawable is drawn through the retained frame target too: the drawable keeps nothing between
// frames, and the target holds what a frame that redraws its damage draws over.
- (void)testSampleableDrawableIsDrawnThroughTheRetainedFrameTarget {
    IPR_REQUIRE_METAL();
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:backdropScene(CGSizeMake(64, 48)) renderScale:2];
    [harness render];
    XCTAssertNotNil([harness.renderer _cppRenderer].frameTarget());
}

@end
