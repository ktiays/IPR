//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRPortalLayer.h"
#import "include/IPRColorMatrixFilter.h"
#import "include/IPRGlassBackgroundFilter.h"
#import "include/IPRSDFLayer.h"
#include <algorithm>
#include <cstdlib>
#include <vector>

static IPRLayer *solid(CGRect frame, simd_float4 color = IPRRed) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

@interface IPRFrameMetricsTests : XCTestCase
@end

@implementation IPRFrameMetricsTests

- (void)testNestedTranslucentContainersFormOneGroup {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size color:simd_make_float4(0, 0, 0, 1)];
    IPRLayer *outer = [IPRLayer new];
    outer.frame = root.bounds;
    outer.opacity = 0.5;
    IPRLayer *inner = [IPRLayer new];
    inner.frame = root.bounds;
    inner.opacity = 0.8;
    for (const CGFloat x : {8.0, 24.0}) {
        IPRLayer *square = [IPRLayer new];
        square.frame = CGRectMake(x, 8, 32, 32);
        square.content = [[IPRSolidColorContent alloc] initWithPixelSize:square.bounds.size color:IPRRed];
        [inner addSublayer:square];
    }
    [outer addSublayer:inner];
    [root addSublayer:outer];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    harness.output.pixelFormat = MTLPixelFormatRGBA16Unorm;
    [harness.renderer _setRecordsFrameMetrics:YES];
    IPRTestOutput *output = [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].offscreenGroups, 1u, @"one group for the two opacities");
    const simd_float4 overlap = [output pixelAtX:32 y:20];
    const simd_float4 single = [output pixelAtX:12 y:20];
    XCTAssertEqualWithAccuracy(overlap.x, 0.4, 2.0 / 255, @"the overlap is grouped");
    XCTAssertEqualWithAccuracy(single.x, 0.4, 2.0 / 255);
    XCTAssertEqualWithAccuracy(overlap.y, 0, 1.0 / 255);
}

- (void)testEachMaterialStageCaptureEndsTheDestinationPass {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 128, 64));
    IPRColorMatrixFilter *filter = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m15 = -.25;
    matrix.m25 = .25;
    filter.colorMatrix = matrix;
    for (NSUInteger material = 0; material < 2; ++material) {
        for (NSUInteger stage = 0; stage < 2; ++stage) {
            IPRBackdropLayer *layer = [IPRBackdropLayer new];
            layer.frame = CGRectMake(material * 64, 0, 32, 32);
            layer.filters = @[filter];
            [root addSublayer:layer];
        }
    }
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].compositePasses, 3u);
    XCTAssertEqual([harness.renderer _lastFrameMetrics].backdropCaptures, 4u);
    IPRAssertPixel(harness.output, 8, 8, simd_make_float4(.5, .5, 0, 1), .01f);
    IPRAssertPixel(harness.output, 136, 8, simd_make_float4(.5, .5, 0, 1), .01f);
}

// Disjoint ungrouped backdrops capture the same pending background pass and composite together in
// the resumed pass (two composite passes); overlapping backdrops split so the second reads the first
// (three composite passes).
- (void)testEachBackdropCaptureEndsTheDestinationPass {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 128, 64));
    IPRColorMatrixFilter *filter = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m15 = -.25;
    matrix.m25 = .25;
    filter.colorMatrix = matrix;
    IPRBackdropLayer *first = [IPRBackdropLayer new];
    first.frame = CGRectMake(0, 0, 32, 32);
    first.filters = @[filter];
    [root addSublayer:first];
    IPRBackdropLayer *second = [IPRBackdropLayer new];
    second.frame = CGRectMake(64, 0, 32, 32);
    second.filters = @[filter];
    [root addSublayer:second];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].compositePasses, 2u);
    IPRAssertPixel(harness.output, 8, 8, simd_make_float4(.75, .25, 0, 1), .01f);
    IPRAssertPixel(harness.output, 136, 8, simd_make_float4(.75, .25, 0, 1), .01f);
    second.frame = CGRectMake(16, 0, 32, 32);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].compositePasses, 3u);
    IPRAssertPixel(harness.output, 40, 8, simd_make_float4(.5, .5, 0, 1), .01f);
}

- (void)testBackdropMarginReadsEarlierNonoverlappingOutput {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 128, 64));
    IPRBackdropLayer *first = [IPRBackdropLayer new];
    first.frame = CGRectMake(0, 0, 32, 64);
    IPRColorMatrixFilter *color = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m11 = 0;
    matrix.m25 = 1;
    color.colorMatrix = matrix;
    first.filters = @[color];
    [root addSublayer:first];
    IPRBackdropLayer *second = [IPRBackdropLayer new];
    second.frame = CGRectMake(40, 0, 48, 64);
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 8;
    second.filters = @[blur];
    [root addSublayer:second];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    NSData *actual = [[[harness render] readback] copy];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].compositePasses, 3u);
    // The reference paints the first backdrop's known result directly before the blur.
    [first removeFromSuperlayer];
    [second removeFromSuperlayer];
    [root addSublayer:solid(CGRectMake(0, 0, 32, 64), simd_make_float4(0, 1, 0, 1))];
    [root addSublayer:second];
    XCTAssertEqualObjects(actual, [[harness render] readback]);
}

// A layer's filter nodes keep its domain: a color matrix
// that writes where its input is transparent draws nothing over a layer that draws nothing, and
// tints the domain of transparent contents.
- (void)testColorGenerationStaysWithinTheLayerDomain {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 128);
    IPRColorMatrixFilter *filter = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m25 = 1;
    matrix.m45 = 0.5;
    filter.colorMatrix = matrix;
    root.filters = @[filter];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    const auto empty = [harness.renderer _lastFrameMetrics];
    IPRAssertPixel(harness.output, 64, 64, IPRClear, .01f);
    XCTAssertEqual(empty.filterNodesInDestination, 0u);
    root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.bounds.size color:IPRClear];
    [harness render];
    const auto rasterized = [harness.renderer _lastFrameMetrics];
    IPRAssertPixel(harness.output, 64, 64, simd_make_float4(0, .5, 0, .5), .01f);
    XCTAssertEqual(rasterized.filterNodesInDestination, 1u);
    XCTAssertEqual(empty.compositePasses + 1, rasterized.compositePasses);
}

- (void)testCollectionPreservesPixelsAndDistinguishesIdleFromForcedRedraw {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *group = [IPRLayer new];
    group.frame = root.frame;
    group.opacity = 0.5;
    [group addSublayer:solid(CGRectMake(0, 0, 32, 32))];
    [group addSublayer:solid(CGRectMake(16, 16, 32, 32), IPRBlue)];
    [root addSublayer:group];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness.renderer _setRecordsFrameMetrics:NO];
    NSData *before = [[[harness render] readback] copy];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    const auto first = [harness.renderer _lastFrameMetrics];
    XCTAssertTrue(first.completed);
    XCTAssertEqual(first.analyzedLayers, 4u);
    XCTAssertEqual(first.atlasRasterAttempts, 0u);
    XCTAssertEqual(first.offscreenGroups, 1u);
    // The group's raster holds what its sublayers draw (0, 0)–(48, 48), not its bounds.
    XCTAssertEqual(first.offscreenPixels, 48u * 48u);
    XCTAssertEqual(first.compositePasses, 2u);
    XCTAssertEqual(first.compositeInstances, 3u);
    XCTAssertEqual(first.poolAllocations, 0u);
    XCTAssertEqual(first.poolHits, first.poolAcquisitions);
    XCTAssertGreaterThan(first.poolResidentBytes, 0u);
    XCTAssertEqualObjects(before, [harness.output readback]);

    [harness.renderer renderIfNeeded];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].sequence, first.sequence);
    group.opacity = 0.25;
    [harness.renderer renderIfNeeded];
    const auto changed = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(changed.sequence, first.sequence + 1);
    XCTAssertEqual(changed.atlasRasterAttempts, 0u);
    // Baseline observation, not a permanent contract: cache work should reduce this later.
    XCTAssertEqual(changed.offscreenGroups, 1u);
    IPRAssertPixel(harness.output, 24, 24, simd_make_float4(0, 0, 0.25, 0.25), 0.01f);
}

- (void)testFailedAtlasAttemptAndNoDrawableDoNotReportFalseSuccess {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 16, 16));
    ((IPRSolidColorContent *)root.content).failRendering = YES;
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    const auto failedContent = [harness.renderer _lastFrameMetrics];
    XCTAssertTrue(failedContent.completed, @"Command completion does not imply content generation succeeded");
    XCTAssertEqual(failedContent.atlasRasterAttempts, 1u);
    XCTAssertEqual(failedContent.atlasRasterPixels, 256u);
    root.bounds = CGRectZero;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].sequence, failedContent.sequence);
}

- (void)testMetricsHandlerReportsSubmissionOutcomes {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 16, 16));
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    std::vector<ipr::FrameMetrics> reported;
    [harness.renderer _setFrameMetricsHandler:[&reported](const ipr::FrameMetrics &metrics) {
        reported.push_back(metrics);
    }];
    [harness render];
    root.opacity = 0.5;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 2u);
    XCTAssertEqual(reported[0].status, ipr::FrameStatus::completed);
    XCTAssertTrue(reported[0].submitted);
    XCTAssertGreaterThan(reported[0].submission, 0u);
    XCTAssertEqual(reported[1].submission, reported[0].submission + 1);
    XCTAssertEqual(reported[1].sequence, reported[0].sequence + 1);
    XCTAssertGreaterThanOrEqual(reported[0].encodeMS, reported[0].finalEncodeMS);
    XCTAssertGreaterThanOrEqual(reported[0].completionLatencyMS, 0.0);
    XCTAssertGreaterThanOrEqual(reported[0].totalMS, reported[0].encodeMS);
    XCTAssertTrue([[NSString stringWithUTF8String:ipr::description(reported[0]).c_str()] containsString:@"status=completed"]);

    // No drawable: the frame is reported without a submission and does not become the last frame.
    root.bounds = CGRectZero;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 3u);
    XCTAssertEqual(reported[2].status, ipr::FrameStatus::notSubmitted);
    XCTAssertFalse(reported[2].submitted);
    XCTAssertEqual(reported[2].submission, 0u);
    XCTAssertEqual([harness.renderer _lastFrameMetrics].sequence, reported[1].sequence);
    [harness.renderer _setFrameMetricsHandler:nullptr];
}

- (void)testProjectionBackdropAndFieldAreRecordedThroughCopiedContexts {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64));
    IPRLayer *projected = solid(CGRectMake(8, 8, 16, 16), IPRBlue);
    projected.transform = CATransform3DMakeRotation(0.2, 0, 0, 1);
    [root addSublayer:projected];
    IPRBackdropLayer *backdrop = [IPRBackdropLayer new];
    backdrop.frame = CGRectMake(0, 0, 32, 32);
    backdrop.filters = @[ [IPRIdentityFilter new] ];
    [root addSublayer:backdrop];
    IPRSDFLayer *field = [IPRSDFLayer new];
    field.frame = CGRectMake(32, 32, 32, 32);
    field.smoothness = 20;
    for (int i = 0; i < 2; ++i) {
        [field addSublayer:IPRMakeSDFCircle(CGPointMake(12 + i * 8, 16), 8)];
    }
    [root addSublayer:field];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertTrue(metrics.completed);
    XCTAssertEqual(metrics.projectionPasses, 1u);
    XCTAssertGreaterThan(metrics.projectionPixels, 0u);
    XCTAssertEqual(metrics.backdropCaptures, 1u);
    // The backdrop's identity filter; the field's visualization is its effect, not a filter.
    XCTAssertEqual(metrics.filterApplications, 1u);
    XCTAssertGreaterThan(metrics.poolAllocations, 0u);
    XCTAssertGreaterThan(metrics.poolAllocatedBytes, 0u);
}

/// Opt-in baseline, kept out of ordinary test timing. No machine-dependent performance gates.
- (void)testPerformanceBaseline {
    if (!std::getenv("IPR_RUN_BASELINE")) {
        XCTSkip(@"Set IPR_RUN_BASELINE=1 for the repeatable rendering baseline");
    }
    IPR_REQUIRE_METAL();
    const int layerCount = std::getenv("IPR_BASELINE_LAYER_COUNT") ? std::clamp(std::atoi(std::getenv("IPR_BASELINE_LAYER_COUNT")), 1, 4096) : 64;
    const int warmupCount = 100;
    const int sampleCount = 500;
    const auto os = NSProcessInfo.processInfo.operatingSystemVersion;
    fprintf(stderr, "IPR_BASELINE_ENV device=%s os=%ld.%ld.%ld warmup=100 samples=500 scale=1 surface=512x512 children=%d\n",
        MTLCreateSystemDefaultDevice().name.UTF8String, (long)os.majorVersion,
        (long)os.minorVersion, (long)os.patchVersion, layerCount);
    for (NSString *scenario in @[ @"static-forced", @"sibling-animation", @"group-opacity", @"projection", @"sdf-merge", @"sdf-static", @"backdrop", @"shadow" ]) {
        @autoreleasepool {
            IPRLayer *root = solid(CGRectMake(0, 0, 512, 512), IPRWhite);
            IPRLayer *subject = [IPRLayer new];
            subject.frame = CGRectMake(64, 64, 256, 256);
            [root addSublayer:subject];
            for (int i = 0; i < layerCount; ++i) {
                [subject addSublayer:solid(CGRectMake((i % 8) * 28, ((i / 8) % 8) * 28, 40, 40), i % 2 ? IPRRed : IPRBlue)];
            }
            IPRBlurFilter *blur = [IPRBlurFilter new];
            blur.radius = 4;
            subject.filters = @[ blur ];
            IPRLayer *sibling = solid(CGRectMake(384, 384, 32, 32));
            [root addSublayer:sibling];
            IPRSDFElementLayer *movingElement = nil;
            CGPoint movingPosition = CGPointZero;
            if ([scenario isEqualToString:@"group-opacity"]) {
                subject.filters = @[];
                subject.opacity = 0.5;
            } else if ([scenario isEqualToString:@"projection"]) {
                subject.transform = CATransform3DMakeRotation(0.1, 0, 0, 1);
            } else if ([scenario isEqualToString:@"shadow"]) {
                // An image shadow (no path): blurs the layer's rendered alpha.
                subject.filters = @[];
                subject.shadowOpacity = 1;
                subject.shadowRadius = 8;
            } else if ([scenario isEqualToString:@"backdrop"]) {
                IPRBackdropLayer *panel = [IPRBackdropLayer new];
                panel.frame = CGRectMake(80, 80, 224, 224);
                panel.filters = @[ blur ];
                subject.filters = @[];
                [root addSublayer:panel];
            } else if ([scenario isEqualToString:@"sdf-merge"] || [scenario isEqualToString:@"sdf-static"]) {
                [subject removeFromSuperlayer];
                IPRSDFLayer *field = [IPRSDFLayer new];
                field.frame = CGRectMake(64, 64, 256, 256);
                field.smoothness = 20;
                for (int i = 0; i < 8; ++i) {
                    IPRSDFElementLayer *element = IPRMakeSDFCircle(CGPointMake(48 + i * 20, 128), 32);
                    [field addSublayer:element];
                    movingElement = element;
                    movingPosition = element.position;
                }
                [root addSublayer:field];
            }
            IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
            [harness.renderer _setRasterCacheEnabled:std::getenv("IPR_BASELINE_DISABLE_RASTER_CACHE") == nullptr];
            [harness.renderer _setRecordsFrameMetrics:YES];
            std::vector<double> times;
            std::vector<ipr::FrameMetrics> samples;
            for (int frame = 0; frame < warmupCount + sampleCount; ++frame) {
                @autoreleasepool {
                    if ([scenario isEqualToString:@"sibling-animation"] || [scenario isEqualToString:@"shadow"]) {
                        sibling.opacity = frame % 2 ? 0.5 : 1;
                    } else if ([scenario isEqualToString:@"group-opacity"]) {
                        subject.opacity = frame % 2 ? 0.25 : 0.75;
                    } else if ([scenario isEqualToString:@"projection"]) {
                        subject.transform = CATransform3DMakeRotation(0.1 + frame * 0.002, 0, 0, 1);
                    } else if ([scenario isEqualToString:@"sdf-merge"]) {
                        movingElement.position = CGPointMake(movingPosition.x + frame % 2, movingPosition.y);
                    } else if ([scenario isEqualToString:@"backdrop"]) {
                        subject.opacity = frame % 2 ? 0.5 : 1;
                    }
                    [harness render];
                    const auto m = [harness.renderer _lastFrameMetrics];
                    XCTAssertTrue(m.completed);
                    if (frame >= warmupCount) {
                        times.push_back(m.totalMS);
                        samples.push_back(m);
                    }
                }
            }
            for (int sample = 0; sample < sampleCount; ++sample) {
                const auto &m = samples[sample];
                fprintf(stderr, "IPR_BASELINE {\"scenario\":\"%s\",\"sample\":%d,\"totalMS\":%.6f,\"analysisMS\":%.6f,\"resourcesMS\":%.6f,\"atlasMS\":%.6f,\"composeMS\":%.6f,\"finalEncodeMS\":%.6f,\"waitMS\":%.6f,\"gpuMS\":%.6f,\"gpuAvailable\":%s,\"layers\":%llu,\"atlasRasters\":%llu,\"offscreenGroups\":%llu,\"offscreenPixels\":%llu,\"filters\":%llu,\"projections\":%llu,\"captures\":%llu,\"compositePasses\":%llu,\"draws\":%llu,\"sdfFieldSurfaces\":%llu,\"sdfFieldPixels\":%llu,\"poolHits\":%llu,\"poolAllocations\":%llu,\"poolBytes\":%llu,\"cacheHits\":%llu,\"cacheBytes\":%llu,\"compositionBuilds\":%llu}\n",
                scenario.UTF8String, sample, m.totalMS, m.analysisMS, m.resourcesMS, m.atlasMS, m.composeMS, m.finalEncodeMS, m.waitMS, m.gpuMS,
                m.gpuTimeAvailable ? "true" : "false", (unsigned long long)m.analyzedLayers,
                (unsigned long long)m.atlasRasterAttempts, (unsigned long long)m.offscreenGroups,
                (unsigned long long)m.offscreenPixels, (unsigned long long)m.filterApplications,
                (unsigned long long)m.projectionPasses, (unsigned long long)m.backdropCaptures,
                (unsigned long long)m.compositePasses, (unsigned long long)m.compositeDrawCalls,
                (unsigned long long)m.sdfFieldSurfaces, (unsigned long long)m.sdfFieldPixels,
                (unsigned long long)m.poolHits, (unsigned long long)m.poolAllocations,
                (unsigned long long)m.poolResidentBytes, (unsigned long long)m.rasterCacheHits,
                (unsigned long long)m.rasterCacheBytes, (unsigned long long)m.sceneCompositionBuilds);
            }
            std::sort(times.begin(), times.end());
            fprintf(stderr, "IPR_BASELINE_SUMMARY scenario=%s medianMS=%.6f p95MS=%.6f\n",
                scenario.UTF8String, (times[sampleCount / 2 - 1] + times[sampleCount / 2]) / 2, times[(times.size() * 95 + 99) / 100 - 1]);
        }
    }
}

- (void)testEncoderAndPoolCountersDescribeOneFilteredGroup {
    IPR_REQUIRE_METAL();
    // The group renders into its filter's input surface, which the root composite draws through the color
    // matrix.
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64));
    IPRLayer *group = solid(CGRectMake(8, 8, 32, 32), IPRBlue);
    IPRColorMatrixFilter *filter = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m15 = .25;
    filter.colorMatrix = matrix;
    group.filters = @[filter];
    [root addSublayer:group];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    // The group raster and the root composite: one encoder each, one descriptor each, and no compute
    // work for solid contents already in the atlas; the one blit is the frame's copy from the retained
    // frame target into the drawable.
    XCTAssertEqual(metrics.renderEncoders, 2u);
    XCTAssertEqual(metrics.passDescriptors, 2u);
    XCTAssertEqual(metrics.filterNodesInDestination, 1u);
    XCTAssertEqual(metrics.blitEncoders, 1u);
    XCTAssertEqual(metrics.computeEncoders, 0u);
    XCTAssertEqual(metrics.blitPixels, 64u * 64u);
    XCTAssertEqual(metrics.bufferAllocations, 0u);
    XCTAssertEqual(metrics.textureAllocations, 0u);
    XCTAssertEqual(metrics.compositePasses, 2u);
    XCTAssertGreaterThan(metrics.poolTextures, 0u);
    XCTAssertGreaterThan(metrics.poolPeakInUseBytes, 0u);
    XCTAssertLessThanOrEqual(metrics.poolPeakInUseBytes, metrics.poolPeakResidentBytes);
    XCTAssertLessThanOrEqual(metrics.poolResidentBytes, metrics.poolPeakResidentBytes);
    XCTAssertEqual(metrics.poolIdleBytes, metrics.poolResidentBytes, @"nothing idle is evicted within the free lifetime of four frames");
    XCTAssertEqual(metrics.poolEvictions, 0u);
    XCTAssertEqual(metrics.poolAllocations, 0u, @"the second frame reuses the first frame's textures");
    XCTAssertEqual(metrics.redrawRequests, 1u, @"the harness requests exactly one redraw per render");
    XCTAssertEqual(metrics.dependencyBuilds, 0u, @"no portal or filter source means no dependency graph");
    NSString *line = [NSString stringWithUTF8String:ipr::description(metrics).c_str()];
    for (NSString *key in @[@"poolAllocatedBytes=", @"poolTextures=", @"poolPeakInUse=", @"poolPeakResident=", @"poolIdle=",
                            @"poolEvictions=", @"renderEncoders=", @"blitEncoders=", @"computeEncoders=",
                            @"blitPixels=",
                            @"passDescriptors=", @"bufferAllocs=", @"textureAllocs=", @"redrawRequests=", @"redrawCallbacks=",
                            @"dependencyBuilds=", @"skippedUnchanged="]) {
        XCTAssertTrue([line containsString:key], @"%@ missing from %@", key, line);
    }
}

// Compute work, MPS kernels and blits are in no pass counter, so their work is counted on its own:
// a glass whose blur profile reaches down to an eighth builds its group's chain in one compute
// encoder, with no MPS kernel and no Gaussian pass, and a blit counts the texels it writes.
- (void)testGlassChainAndBlitsHaveTheirOwnCounters {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 128, 64);
    CGImageRef image = IPRCreateTestImage(128, 64, IPRTestImageChecker, 6);
    root.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    CGImageRelease(image);
    IPRBackdropLayer *panel = [IPRBackdropLayer new];
    panel.frame = CGRectMake(16, 8, 96, 48);
    IPRSDFLayer *shape = [IPRSDFLayer new];
    shape.frame = panel.bounds;
    shape.effect = [IPRSDFOutputEffect new];
    [shape addSublayer:IPRMakeSDFElement(CGRectMake(4, 4, 88, 40), 12, IPRCornerCurveCircular)];
    [panel addSublayer:shape];
    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    glass.shape = shape;
    auto blur = glass.blur;
    blur.radius = 5;
    blur.widths = (IPRBlurWidths){1, 0.5, 0.25, 0.125};
    glass.blur = blur;
    panel.filters = @[glass];
    [root addSublayer:panel];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:3];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    const auto first = [harness.renderer _lastFrameMetrics];
    // The image's upload into the atlas, one copy of its 128 x 64 texels, and the frame's copy from the
    // retained frame target into the 384 x 192 drawable.
    XCTAssertEqual(first.blitEncoders, 2u);
    XCTAssertEqual(first.blitPixels, 128u * 64u + 384u * 192u);
    panel.position = CGPointMake(panel.position.x + 1, panel.position.y);
    [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    // A frame that redraws its damage copies the drawn region into the retained frame target first.
    const bool redrewDamage = metrics.damageDrawnPixels < 384u * 192u;
    XCTAssertEqual(metrics.blitEncoders, redrewDamage ? 2u : 1u);
    XCTAssertEqual(metrics.blitPixels, (redrewDamage ? metrics.damageDrawnPixels : 0u) + 384u * 192u);
    // The glass reads its group's chain, built in one compute
    // encoder: no MPS and no Gaussian pass. On a GPU with image blocks the group's capture is the
    // compute form's dispatch, which the chain's dispatches join in
    // the same encoder.
    XCTAssertEqual(metrics.computeEncoders, 1u);
}

/// A static row of glass backdrops inside an opacity container over a gradient, with one
/// projected portal replay. The assertions pin the per-frame object counts so pass-reduction work
/// changes them deliberately.
- (void)testTabBarLikeSceneObjectCountBaseline {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 320, 120);
    CGImageRef gradient = IPRCreateTestImage(320, 120, IPRTestImageGradient);
    root.content = [[IPRLayerImageContent alloc] initWithCGImage:gradient];
    CGImageRelease(gradient);
    IPRLayer *bar = [IPRLayer new];
    bar.frame = CGRectMake(20, 30, 280, 60);
    bar.opacity = 0.9;
    for (int index = 0; index < 4; ++index) {
        IPRBackdropLayer *tab = [IPRBackdropLayer new];
        tab.frame = CGRectMake(index * 70, 0, 60, 60);
        IPRBlurFilter *blur = [IPRBlurFilter new];
        blur.radius = 3;
        IPRColorMatrixFilter *tint = [IPRColorMatrixFilter new];
        IPRColorMatrix matrix = IPRColorMatrixIdentity;
        matrix.m15 = .1;
        tint.colorMatrix = matrix;
        tab.filters = @[blur, tint];
        [bar addSublayer:tab];
    }
    [root addSublayer:bar];
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(40, 10, 100, 40);
    portal.sourceLayer = bar;
    portal.transform = CATransform3DMakeScale(1.1, 1.1, 1);
    [root addSublayer:portal];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    portal.position = CGPointMake(92, 31);
    [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    NSLog(@"IPR_TABBAR_BASELINE %s", ipr::description(metrics).c_str());
    // Pyramid blur passes (downsample, two narrow passes, upsample per blur): keep render encoder
    // and pass descriptor counts bounded for this 12-layer scene.
    if (!getenv("IPR_POISON_RELEASED")) {   // poisoning adds one clear pass per release
        XCTAssertLessThanOrEqual(metrics.renderEncoders, 61u);
        XCTAssertLessThanOrEqual(metrics.passDescriptors, 61u);
    }
    XCTAssertLessThanOrEqual(metrics.blitEncoders, 2u);
    XCTAssertEqual(metrics.textureAllocations, 0u, @"projection mip chains come from the pool");
    XCTAssertEqual(metrics.bufferAllocations, 0u);
    XCTAssertEqual(metrics.poolAllocations, 0u, @"a moved portal reuses the previous frame's textures");
    XCTAssertEqual(metrics.dependencyBuilds, 0u, @"a moved portal keeps the dependency graph");
}

/// The dependency graph is rebuilt only when the nodes, the bindings or the failure flags that
/// feed it change; a repeated or merely moved frame reuses it, and its pixels do not depend on
/// which frame built it.
- (void)testDependencyBuildSkipsRepeatedFramesAndTracksFailures {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 160, 100), IPRWhite);
    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(10, 10, 60, 40);
    IPRSolidColorContent *content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(30, 20) color:IPRRed];
    IPRLayer *inner = [IPRLayer new];
    inner.frame = CGRectMake(5, 5, 30, 20);
    inner.content = content;
    [source addSublayer:inner];
    [root addSublayer:source];
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(80, 40, 60, 40);
    portal.sourceLayer = source;
    [root addSublayer:portal];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dependencyBuilds, 1u);
    NSData *reference = [[harness.output readback] copy];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dependencyBuilds, 0u, @"an identical frame reuses the graph");
    XCTAssertEqualObjects(reference, [harness.output readback]);
    portal.position = CGPointMake(111, 61);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dependencyBuilds, 0u, @"a moved consumer reuses the graph");
    // A content failure is not a graph input: the graph is kept and the frame still composes.
    content.failRendering = YES;
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dependencyBuilds, 0u, @"a content failure keeps the graph");
    content.failRendering = NO;
    portal.position = CGPointMake(110, 60);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dependencyBuilds, 0u);
    XCTAssertEqualObjects(reference, [harness.output readback], @"recovery matches the first frame");
    // A recursive reference fails nodes and changes the replayed structure: rebuilt, then rebuilt
    // again on recovery, with the first frame's pixels.
    portal.sourceLayer = root;
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dependencyBuilds, 1u, @"a failed reference rebuilds");
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dependencyBuilds, 0u);
    portal.sourceLayer = source;
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dependencyBuilds, 1u, @"recovery rebuilds");
    XCTAssertEqualObjects(reference, [harness.output readback], @"the rebuilt frame matches the first");
    [source addSublayer:solid(CGRectMake(40, 20, 10, 10), IPRBlue)];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dependencyBuilds, 1u, @"a structural change rebuilds");
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dependencyBuilds, 0u);
}

/// Pass records reconcile with the encoder and draw counters: one record per encoder, every
/// record attributed, and the composite draws account for every composite instance.
static void assertPassRecordsReconcile(const ipr::FrameMetrics &metrics) {
    XCTAssertTrue(metrics.recordsPasses);
    XCTAssertEqual(metrics.passes.size(), metrics.renderEncoders + metrics.blitEncoders + metrics.computeEncoders);
    uint64_t recordedDraws = 0;
    for (const auto &pass : metrics.passes) {
        XCTAssertNotEqual(pass.reason, ipr::RenderPassReason::unattributed, @"%s pass without a reason", ipr::description(pass.kind));
        if (pass.kind == ipr::EncoderKind::render) {
            XCTAssertGreaterThan(pass.width, 0u);
            XCTAssertGreaterThan(pass.height, 0u);
        } else {
            XCTAssertEqual(pass.drawCount, 0u);
        }
        XCTAssertEqual(pass.firstDraw, recordedDraws, @"a pass's draws follow the previous pass's");
        recordedDraws += pass.drawCount;
    }
    XCTAssertEqual(recordedDraws, metrics.draws.size());
    uint64_t compositeDraws = 0;
    uint64_t compositeInstances = 0;
    for (const auto &draw : metrics.draws) {
        XCTAssertLessThan(draw.pass, metrics.passes.size());
        XCTAssertFalse(draw.pipeline.empty(), @"every pipeline is labeled");
        XCTAssertEqual(draw.unclippedInstances + draw.circularClipInstances + draw.continuousClipInstances + draw.multipleClipInstances,
            draw.instances);
        XCTAssertLessThanOrEqual(draw.firstLayer + draw.layerCount, metrics.drawLayers.size());
        // Every composite list pipeline: the variants and the solid fills.
        if (draw.pipeline.starts_with("composite") || draw.pipeline.starts_with("solidFill") ||
            draw.pipeline.find("CompositeFragment") != std::string::npos) {
            compositeDraws += 1;
            compositeInstances += draw.instances;
        }
    }
    XCTAssertEqual(compositeDraws, metrics.compositeDrawCalls);
    XCTAssertEqual(compositeInstances, metrics.compositeInstances);
    XCTAssertFalse(metrics.passes.empty());
    // A frame is drawn into the retained frame target and ends with its copy into the drawable.
    XCTAssertEqual(metrics.passes.back().kind, ipr::EncoderKind::blit);
    XCTAssertEqual(metrics.passes.back().reason, ipr::RenderPassReason::copy);
    const auto lines = ipr::passDescriptions(metrics);
    const auto recordLines = std::count_if(lines.begin(), lines.end(), [](const std::string &line) {
        return line.starts_with("IPR_PASS ") || line.starts_with("IPR_DRAW ");
    });
    XCTAssertEqual((size_t)recordLines, metrics.passes.size() + metrics.draws.size());
    XCTAssertEqual(lines.size(), (size_t)recordLines);
    for (const auto &line : lines) {
        XCTAssertEqual(line.find("unattributed"), std::string::npos, @"%s", line.c_str());
    }
    // The per-reason totals, counted without pass details, equal the pass records' totals.
    std::array<ipr::PassReasonTotals, ipr::renderPassReasonCount> recorded{};
    uint64_t segments = 0;
    uint32_t frameTarget = 0;
    for (const auto &pass : metrics.passes) {
        auto &totals = recorded[static_cast<size_t>(pass.reason)];
        ++totals.passes;
        totals.validPixels += static_cast<uint64_t>(pass.validWidth) * pass.validHeight;
        totals.allocatedPixels += static_cast<uint64_t>(pass.width) * pass.height;
        XCTAssertLessThanOrEqual(pass.validWidth, pass.width);
        XCTAssertLessThanOrEqual(pass.validHeight, pass.height);
        if (pass.kind == ipr::EncoderKind::render && pass.reason == ipr::RenderPassReason::final && frameTarget == 0) {
            frameTarget = pass.target;
        }
        if (pass.kind == ipr::EncoderKind::render && pass.target == frameTarget) {
            ++segments;
        }
    }
    uint64_t surfaces = 0;
    for (size_t reason = 0; reason < ipr::renderPassReasonCount; ++reason) {
        const auto &totals = metrics.reasons[reason];
        const char *name = ipr::description(static_cast<ipr::RenderPassReason>(reason));
        XCTAssertEqual(totals.passes, recorded[reason].passes, @"%s passes", name);
        XCTAssertEqual(totals.validPixels, recorded[reason].validPixels, @"%s valid pixels", name);
        XCTAssertEqual(totals.allocatedPixels, recorded[reason].allocatedPixels, @"%s allocated pixels", name);
        surfaces += totals.surfaces;
    }
    XCTAssertEqual(metrics.reasons[static_cast<size_t>(ipr::RenderPassReason::unattributed)].surfaces, 0u,
        @"every surface is acquired under a reason");
    // Every surface comes from the pool but the retained frame target, which the renderer owns.
    XCTAssertLessThanOrEqual(surfaces, metrics.poolAcquisitions + 1, @"surfaces come from the pool");
    XCTAssertGreaterThan(metrics.frameTargetSegments, 0u);
    XCTAssertEqual(metrics.frameTargetSegments, segments, @"segments are the render passes on the frame target");
}

- (void)testPassRecordsAttributeEveryEncoderOfAFilteredGroup {
    IPR_REQUIRE_METAL();
    // The group renders into its filter's input surface, which the root composite draws through
    // the color matrix.
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64));
    root.name = @"root layer";
    IPRLayer *group = solid(CGRectMake(8, 8, 32, 32), IPRBlue);
    group.name = @"tinted";
    IPRColorMatrixFilter *filter = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = IPRColorMatrixIdentity;
    matrix.m15 = .25;
    filter.colorMatrix = matrix;
    group.filters = @[filter];
    [root addSublayer:group];
    IPRLayer *clipped = solid(CGRectMake(44, 8, 16, 16), IPRGreen);
    clipped.cornerRadius = 4;
    clipped.clipToBounds = YES;
    [root addSublayer:clipped];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness.renderer _setRecordsPasses:NO];
    [harness render];
    XCTAssertTrue([harness.renderer _lastFrameMetrics].passes.empty(), @"pass details are recorded only on request");
    XCTAssertTrue([harness.renderer _lastFrameMetrics].draws.empty());
    [harness.renderer _setRecordsPasses:YES];
    [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    assertPassRecordsReconcile(metrics);
    if (!getenv("IPR_POISON_RELEASED")) {   // poisoning adds one clear pass per release
        XCTAssertEqual(metrics.passes.size(), 3u, @"the group raster, the root composite and the frame's copy");
    }
    XCTAssertEqual(metrics.passes.back().reason, ipr::RenderPassReason::copy);
    const auto &filterTotals = metrics.reasons[static_cast<size_t>(ipr::RenderPassReason::filter)];
    XCTAssertEqual(filterTotals.surfaces, 1u, @"the group raster, the matrix's input surface");
    XCTAssertEqual(filterTotals.validPixels, 32u * 32u, @"the raster renders the group's extent");
    XCTAssertGreaterThanOrEqual(filterTotals.allocatedPixels, filterTotals.validPixels);
    XCTAssertEqual(metrics.frameTargetSegments, 1u, @"nothing interrupts the frame target");
    const auto filterPasses = std::count_if(metrics.passes.begin(), metrics.passes.end(), [](const auto &pass) {
        return pass.reason == ipr::RenderPassReason::filter;
    });
    XCTAssertEqual(filterPasses, 1, @"the group raster is the filter's");
    bool namesRoot = false;
    bool namesGroup = false;
    for (const auto &[identity, name] : metrics.layerNames) {
        namesRoot = namesRoot || name == "root_layer";
        namesGroup = namesGroup || name == "tinted";
    }
    XCTAssertTrue(namesRoot, @"names are recorded without separators");
    XCTAssertTrue(namesGroup);
    uint32_t clippedInstances = 0;
    for (const auto &draw : metrics.draws) {
        clippedInstances += draw.circularClipInstances + draw.continuousClipInstances;
    }
    XCTAssertEqual(clippedInstances, 1u, @"only the rounded layer carries an analytic clip");
    const auto finalPass = *std::find_if(metrics.passes.rbegin(), metrics.passes.rend(), [](const auto &pass) {
        return pass.reason == ipr::RenderPassReason::final;
    });
    uint64_t finalPixels = 0;
    for (uint32_t index = 0; index < finalPass.drawCount; ++index) {
        finalPixels += metrics.draws[finalPass.firstDraw + index].shadedPixels;
    }
    // The rounded layer draws only its content, which carries the rounded shape itself, so it takes no
    // MaskCorners bracket.
    XCTAssertEqual(metrics.cornerMasks, 0u);
    XCTAssertEqual(finalPixels, 64u * 64u + 32u * 32u + 16u * 16u, @"each composite instance shades its frame");
}

- (void)testPassRecordsAttributeEveryEncoderOfATabBarLikeScene {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 320, 120);
    CGImageRef gradient = IPRCreateTestImage(320, 120, IPRTestImageGradient);
    root.content = [[IPRLayerImageContent alloc] initWithCGImage:gradient];
    CGImageRelease(gradient);
    IPRLayer *bar = [IPRLayer new];
    bar.frame = CGRectMake(20, 30, 280, 60);
    bar.opacity = 0.9;
    for (int index = 0; index < 4; ++index) {
        IPRBackdropLayer *tab = [IPRBackdropLayer new];
        tab.frame = CGRectMake(index * 70, 0, 60, 60);
        IPRBlurFilter *blur = [IPRBlurFilter new];
        blur.radius = 3;
        tab.filters = @[blur];
        [bar addSublayer:tab];
    }
    [root addSublayer:bar];
    IPRPortalLayer *portal = [IPRPortalLayer new];
    portal.frame = CGRectMake(40, 10, 100, 40);
    portal.sourceLayer = bar;
    // A slight rotation keeps the portal projected; an axis-aligned scale alone draws its replay
    // under its context mapping.
    portal.transform = CATransform3DConcat(CATransform3DMakeRotation(0.05, 0, 0, 1), CATransform3DMakeScale(1.1, 1.1, 1));
    [root addSublayer:portal];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness.renderer _setRecordsPasses:YES];
    [harness render];
    assertPassRecordsReconcile([harness.renderer _lastFrameMetrics]);
    portal.position = CGPointMake(92, 31);
    [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    assertPassRecordsReconcile(metrics);
    const auto passes = [&](ipr::RenderPassReason reason) {
        return std::count_if(metrics.passes.begin(), metrics.passes.end(), [&](const auto &pass) { return pass.reason == reason; });
    };
    XCTAssertGreaterThan(passes(ipr::RenderPassReason::backdrop), 0);
    XCTAssertGreaterThan(passes(ipr::RenderPassReason::projection), 0);
    XCTAssertGreaterThan(passes(ipr::RenderPassReason::groupOpacity), 0);
}

- (void)testRasterCacheMissesAreClassified {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 128, 128), IPRWhite);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(16, 16, 64, 64);
    group.opacity = 0.5;
    IPRLayer *child = solid(CGRectMake(0, 0, 40, 40), IPRRed);
    [group addSublayer:child];
    [group addSublayer:solid(CGRectMake(24, 24, 40, 40), IPRBlue)];
    [root addSublayer:group];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheMissAbsent, 1u, @"the first frame has no entry");
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheMissPending, 1u, @"the second observation establishes stability");
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u);
    child.position = CGPointMake(24, 22);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheMissRevision, 1u, @"a moved child changes the revision");
    [harness render];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 1u);
    group.position = CGPointMake(48.5, 48.5);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheMissGeometry, 1u, @"a subpixel move changes the raster phase");
    const auto metrics = [harness.renderer _lastFrameMetrics];
    NSString *line = [NSString stringWithUTF8String:ipr::description(metrics).c_str()];
    for (NSString *key in @[@"cacheMissAbsent=", @"cacheMissPending=", @"cacheMissRevision=", @"cacheMissRouting=", @"cacheMissGeometry=",
                            @"cacheIneligible=", @"imageBytes="]) {
        XCTAssertTrue([line containsString:key], @"%@ missing from %@", key, line);
    }
}

@end
