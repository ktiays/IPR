//
//  Created by ktiays on 2026/9/21.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "Bridge/IPRRenderContext+Private.h"
#import "include/IPRLayerImageContent.h"
#include "Metal/Filters/FilterRegistry.h"
#include "Metal/LayerRenderer.h"
#include <stdexcept>
#include <vector>

namespace {
/// A native filter whose pass opens a render task and never ends it: the defect a frame must not
/// survive.
class OpenPassFilter : public ipr::Filter {
public:
    std::shared_ptr<ipr::Filter> makeCopy() const override { return std::make_shared<OpenPassFilter>(*this); }
};

class OpenPassFilterPass : public ipr::metal::FilterPass {
public:
    std::optional<ipr::metal::FilterOutput> apply(const ipr::metal::FilterInputs &inputs, ipr::metal::RenderContext &context) override {
        if (!inputs.result) {
            return std::nullopt;
        }
        MTLRenderPassDescriptor *pass = ipr::metal::makeRenderPassDescriptor(context.frameMetrics.get());
        pass.colorAttachments[0].texture = ipr::metal::texture(inputs.result->surface);
        pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        (void)ipr::metal::beginRenderPass(context.currentCommandBuffer, pass, context.frameMetrics.get());
        return ipr::metal::FilterOutput{inputs.result->surface, inputs.result->encoding};
    }
};

std::unique_ptr<ipr::metal::FilterPass> createOpenPassFilterPass(const ipr::Filter &) {
    return std::make_unique<OpenPassFilterPass>();
}

void registerOpenPassFilterPass() {
    static const bool registered = [] {
        ipr::metal::registerFilterPassFactory({ipr::metal::matchesFilter<OpenPassFilter>, createOpenPassFilterPass});
        return true;
    }();
    (void)registered;
}
} // namespace

static IPRLayer *solid(CGRect frame, simd_float4 color = IPRRed) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

/// A layer at `frame` showing an opaque `size` x `size` image of one color.
static IPRLayer *imageLayer(CGRect frame, size_t size, simd_float4 color) {
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(nullptr, size, size, 8, size * 4, space, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    CGContextSetRGBFillColor(context, color.x, color.y, color.z, color.w);
    CGContextFillRect(context, CGRectMake(0, 0, size, size));
    CGImageRef image = CGBitmapContextCreateImage(context);
    CGContextRelease(context);
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRLayerImageContent alloc] initWithCGImage:image];
    CGImageRelease(image);
    return layer;
}

/// An external filter that opens a pass on its input through the context's own pass helper and
/// returns with it open, its input unchanged.
@interface IPROpenPassFilter : NSObject <IPRFilter>
@property (nonatomic, readonly) BOOL leftPassOpen;
@end

@implementation IPROpenPassFilter
- (IPRFilterOutput *)applyWithInputs:(IPRFilterInputs *)inputs context:(IPRRenderContext *)context {
    auto &native = [context _cppRenderContext];
    MTLRenderPassDescriptor *pass = ipr::metal::makeRenderPassDescriptor(nullptr);
    pass.colorAttachments[0].texture = inputs.result.texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    native.currentRenderTask = ipr::metal::beginRenderPass(native.currentCommandBuffer, pass, nullptr);
    _leftPassOpen = context.currentRenderCommandEncoder != nil;
    return [IPRFilterOutput outputWithTexture:inputs.result.texture encoding:inputs.result.encoding];
}
@end

/// A test output that can withhold its drawable or fail while scheduling presentation.
@interface IPRControllableOutput : IPRTestOutput
@property (nonatomic, assign) BOOL withholdsDrawable;
@property (nonatomic, assign) BOOL failsPresentation;
@property (nonatomic, readonly) NSUInteger presentationCount;
@end

@implementation IPRControllableOutput
- (void)renderInContext:(IPRRenderContext *)renderContext drawActions:(void (NS_NOESCAPE ^)(id<MTLTexture>))drawingActions {
    if (_withholdsDrawable) {
        return;
    }
    [super renderInContext:renderContext drawActions:drawingActions];
}
- (void)schedulePresentationInContext:(IPRRenderContext *)renderContext commandBuffer:(id<MTLCommandBuffer>)commandBuffer {
    ++_presentationCount;
    if (_failsPresentation) {
        throw std::runtime_error("presentation failed");
    }
}
@end

@interface IPRFrameSubmissionTests : XCTestCase
@end

@implementation IPRFrameSubmissionTests

- (IPRTestHarness *)harnessWithRoot:(IPRLayer *)root output:(IPRTestOutput *)output waits:(BOOL)waits {
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    if (!harness) {
        return nil;
    }
    harness.renderer.waitsForCompletion = waits;
    if (output) {
        harness.renderer.output = output;
    }
    [harness.renderer _setRecordsFrameMetrics:YES];
    return harness;
}

/// A group rendered offscreen so the raster cache has something to hold after two frames.
- (IPRLayer *)cachedRootWithGroup:(IPRLayer **)groupOut leaf:(IPRLayer **)leafOut {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 32, 32);
    IPRLayer *group = [IPRLayer new];
    group.frame = root.frame;
    group.opacity = 0.5;
    IPRLayer *leaf = solid(CGRectMake(0, 0, 16, 16));
    [group addSublayer:leaf];
    [group addSublayer:solid(CGRectMake(8, 8, 16, 16), IPRBlue)];
    [root addSublayer:group];
    if (groupOut) {
        *groupOut = group;
    }
    if (leafOut) {
        *leafOut = leaf;
    }
    return root;
}

- (void)testRasterCacheAdmitsThroughTheResourceBudget {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [self cachedRootWithGroup:nullptr leaf:nullptr];
    IPRTestOutput *output = [IPRTestOutput new];
    IPRTestHarness *harness = [self harnessWithRoot:root output:output waits:YES];
    auto &renderer = [harness.renderer _cppRenderer];
    auto &budget = renderer.resourceBudget();
    using ipr::rendering::ResourceCategory;

    // Cold: the second identical frame stores the group's raster through the budget.
    [harness render];
    [harness render];
    auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertGreaterThan(metrics.rasterCacheBytes, 0u);
    XCTAssertEqual(budget.bytes(ResourceCategory::Raster), metrics.rasterCacheBytes);
    XCTAssertEqual(metrics.resourceAdmissions, 1u);
    XCTAssertEqual(metrics.resourceBudgetBytes, budget.totalBytes());
    XCTAssertGreaterThanOrEqual(metrics.resourceResidentBytes, metrics.rasterCacheBytes + metrics.atlasBytes);
    NSData *cachedPixels = [[output readback] copy];

    // Warm: later frames replay it without admitting anything new.
    [harness.renderer setNeedsRedraw];
    [harness.renderer renderIfNeeded];
    metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertGreaterThan(metrics.rasterCacheHits, 0u);
    XCTAssertEqual(metrics.resourceAdmissions, 0u);

    // Memory pressure: every entry leaves the budget; the frame is drawn again from scratch.
    renderer.releaseTransientResources();
    XCTAssertEqual(budget.bytes(ResourceCategory::Raster), 0u);
    [harness.renderer renderIfNeeded];
    metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.rasterCacheHits, 0u);
    XCTAssertTrue([[output readback] isEqualToData:cachedPixels]);

    // A total without room for the raster rejects it; the frame is unchanged.
    budget.setTotalBytes(budget.residentBytes() + 1);
    for (int frame = 0; frame < 3; ++frame) {
        [harness.renderer setNeedsRedraw];
        [harness.renderer renderIfNeeded];
    }
    metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.rasterCacheBytes, 0u);
    XCTAssertEqual(metrics.rasterCacheHits, 0u);
    XCTAssertGreaterThan(metrics.resourceRejections, 0u);
    XCTAssertTrue([[output readback] isEqualToData:cachedPixels]);
}

- (void)testWithheldDrawableKeepsCachesAndPendingInvalidations {
    IPR_REQUIRE_METAL();
    IPRLayer *leaf = nil;
    IPRLayer *root = [self cachedRootWithGroup:nullptr leaf:&leaf];
    IPRControllableOutput *output = [IPRControllableOutput new];
    IPRTestHarness *harness = [self harnessWithRoot:root output:output waits:YES];
    [harness render];
    [harness render];
    const auto cached = [harness.renderer _lastFrameMetrics].rasterCacheBytes;
    XCTAssertGreaterThan(cached, 0u);
    std::vector<ipr::FrameMetrics> reported;
    [harness.renderer _setFrameMetricsHandler:[&reported](const ipr::FrameMetrics &metrics) {
        reported.push_back(metrics);
    }];
    auto &renderer = [harness.renderer _cppRenderer];

    // A redraw without changes meets a withheld drawable: nothing is committed and every cache
    // survives for the retry.
    output.withholdsDrawable = YES;
    [harness.renderer setNeedsRedraw];
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 1u);
    if (reported.size() != 1) {
        return;
    }
    XCTAssertEqual(reported[0].status, ipr::FrameStatus::notSubmitted);
    XCTAssertTrue(renderer.needsRedraw(), @"a frame without a drawable leaves the redraw pending");
    XCTAssertEqual(renderer.frameSubmissions()->inFlightCount(), 0u);
    output.withholdsDrawable = NO;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 2u);
    if (reported.size() != 2) {
        return;
    }
    XCTAssertEqual(reported[1].status, ipr::FrameStatus::completed);
    XCTAssertGreaterThan(reported[1].rasterCacheHits, 0u, @"the group's cached raster survived the withheld frame");
    XCTAssertEqual(reported[1].rasterCacheBytes, cached);
    XCTAssertEqual(reported[1].atlasRasterAttempts, 0u);

    // A content invalidation raised before a withheld drawable is served by the retry.
    leaf.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 16) color:IPRBlue];
    output.withholdsDrawable = YES;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 3u);
    XCTAssertTrue(renderer.needsRedraw());
    output.withholdsDrawable = NO;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 4u);
    if (reported.size() != 4) {
        return;
    }
    XCTAssertEqual(reported[3].status, ipr::FrameStatus::completed);
    XCTAssertGreaterThanOrEqual(reported[3].atlasRasterAttempts, 1u, @"the invalidated content was rasterized on the retry");
    IPRAssertPixel(output, 4, 4, simd_make_float4(0, 0, 0.5, 0.5), 0.02f);
    [harness.renderer _setFrameMetricsHandler:nullptr];
}

- (void)testFailureBeforeCommitCancelsTheRecordAndRestoresState {
    IPR_REQUIRE_METAL();
    IPRLayer *leaf = nil;
    IPRLayer *root = [self cachedRootWithGroup:nullptr leaf:&leaf];
    IPRControllableOutput *output = [IPRControllableOutput new];
    IPRTestHarness *harness = [self harnessWithRoot:root output:output waits:YES];
    [harness render];
    [harness render];
    XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].rasterCacheBytes, 0u);
    leaf.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 16) color:IPRBlue];
    output.failsPresentation = YES;
    const NSUInteger presentedBefore = output.presentationCount;
    bool threw = false;
    try {
        [harness.renderer renderIfNeeded];
    } catch (const std::runtime_error &) {
        threw = true;
    }
    XCTAssertTrue(threw);
    XCTAssertEqual(output.presentationCount, presentedBefore + 1);
    auto &renderer = [harness.renderer _cppRenderer];
    XCTAssertEqual(renderer.frameSubmissions()->inFlightCount(), 0u, @"the record created before commit was cancelled");
    XCTAssertTrue(renderer.needsRedraw());
    output.failsPresentation = NO;
    [harness.renderer renderIfNeeded];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    XCTAssertEqual(metrics.status, ipr::FrameStatus::completed);
    XCTAssertEqual(metrics.rasterCacheHits, 0u, @"results stored from the uncommitted frame were discarded");
    XCTAssertGreaterThanOrEqual(metrics.atlasRasterAttempts, 1u, @"contents were rasterized again");
    IPRAssertPixel(output, 4, 4, simd_make_float4(0, 0, 0.5, 0.5), 0.02f);
}

// A render task left open at the frame's end abandons the frame as a failed encoding does: nothing
// is committed or presented, the record says it was not submitted, and the redraw stays pending.
- (void)testOpenRenderTaskAbandonsTheFrame {
    IPR_REQUIRE_METAL();
    registerOpenPassFilterPass();
    IPRLayer *group = nil;
    IPRLayer *root = [self cachedRootWithGroup:&group leaf:nullptr];
    IPRControllableOutput *output = [IPRControllableOutput new];
    IPRTestHarness *harness = [self harnessWithRoot:root output:output waits:YES];
    [harness render];
    [harness render];
    XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].rasterCacheBytes, 0u);
    std::vector<ipr::FrameMetrics> reported;
    [harness.renderer _setFrameMetricsHandler:[&reported](const ipr::FrameMetrics &metrics) {
        reported.push_back(metrics);
    }];
    auto &renderer = [harness.renderer _cppRenderer];
    const NSUInteger presentedBefore = output.presentationCount;
    const NSUInteger framesBefore = output.frameCount;
    const auto submissionsBefore = [harness.renderer _lastFrameMetrics].submission;

    [group _cppLayer]->setFilters({std::make_shared<OpenPassFilter>()});
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 1u);
    if (reported.size() != 1) {
        return;
    }
    XCTAssertEqual(reported[0].status, ipr::FrameStatus::notSubmitted);
    XCTAssertFalse(reported[0].submitted);
    XCTAssertEqual(output.presentationCount, presentedBefore, @"the abandoned frame is not presented");
    XCTAssertEqual(output.frameCount, framesBefore + 1, @"the output's callback ran");
    XCTAssertEqual(renderer.frameSubmissions()->inFlightCount(), 0u, @"nothing was committed");
    XCTAssertEqual([harness.renderer _lastFrameMetrics].submission, submissionsBefore);
    XCTAssertTrue(renderer.needsRedraw());

    [group _cppLayer]->setFilters({});
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 2u);
    if (reported.size() != 2) {
        return;
    }
    XCTAssertEqual(reported[1].status, ipr::FrameStatus::completed);
    XCTAssertEqual(output.presentationCount, presentedBefore + 1);
}

// A frame abandoned after it stored a minified image's mipmapped texture never wrote the texture's
// levels: the redraw makes the texture again and draws the image.
- (void)testAbandonedFrameDropsTheImageTextureItStored {
    IPR_REQUIRE_METAL();
    registerOpenPassFilterPass();
    IPRLayer *group = nil;
    IPRLayer *root = [self cachedRootWithGroup:&group leaf:nullptr];
    IPRControllableOutput *output = [IPRControllableOutput new];
    IPRTestHarness *harness = [self harnessWithRoot:root output:output waits:YES];
    std::vector<ipr::FrameMetrics> reported;
    [harness.renderer _setFrameMetricsHandler:[&reported](const ipr::FrameMetrics &metrics) {
        reported.push_back(metrics);
    }];
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 1u);
    XCTAssertEqual(reported.back().imageTextureBytes, 0u);

    // Minified eight times and sampled trilinearly: the image is drawn from its own mip chain.
    IPRLayer *picture = imageLayer(CGRectMake(24, 0, 8, 8), 64, IPRGreen);
    picture.minificationFilter = IPRLayerContentFilterTrilinear;
    [root addSublayer:picture];
    [group _cppLayer]->setFilters({std::make_shared<OpenPassFilter>()});
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 2u);
    XCTAssertEqual(reported.back().status, ipr::FrameStatus::notSubmitted);

    [group _cppLayer]->setFilters({});
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 3u);
    XCTAssertEqual(reported.back().status, ipr::FrameStatus::completed);
    XCTAssertGreaterThan(reported.back().imageTextureBytes, 0u);
    IPRAssertPixel(output, 28, 4, IPRGreen, 0.02f);
    [harness.renderer _setFrameMetricsHandler:nullptr];
}

// A frame abandoned after it grew the shared atlas neither copied the kept slots into the new
// texture nor rasterized into it. The redraw rasterizes every content of the tree again, and a
// content that left the tree before the redraw and returns with its raster current gets a new slot.
- (void)testAbandonedFrameThatGrewTheAtlasLeavesNoUnwrittenSlot {
    IPR_REQUIRE_METAL();
    registerOpenPassFilterPass();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 320, 320);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(0, 16, 16, 16);
    group.opacity = 0.5;
    [group addSublayer:solid(CGRectMake(0, 0, 16, 16))];
    [root addSublayer:group];
    [root addSublayer:imageLayer(CGRectMake(0, 0, 16, 16), 16, IPRRed)];
    IPRLayer *kept = imageLayer(CGRectMake(16, 0, 16, 16), 16, IPRBlue);
    [root addSublayer:kept];
    IPRControllableOutput *output = [IPRControllableOutput new];
    IPRTestHarness *harness = [self harnessWithRoot:root output:output waits:YES];
    std::vector<ipr::FrameMetrics> reported;
    [harness.renderer _setFrameMetricsHandler:[&reported](const ipr::FrameMetrics &metrics) {
        reported.push_back(metrics);
    }];
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 1u);
    const uint64_t atlasBytes = reported.back().atlasBytes;
    XCTAssertGreaterThan(atlasBytes, 0u);

    // An image too large for the atlas's free space grows it in the abandoned frame.
    [root addSublayer:imageLayer(CGRectMake(32, 32, 256, 256), 256, IPRGreen)];
    [group _cppLayer]->setFilters({std::make_shared<OpenPassFilter>()});
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 2u);
    XCTAssertEqual(reported.back().status, ipr::FrameStatus::notSubmitted);

    [kept removeFromSuperlayer];
    [group _cppLayer]->setFilters({});
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.back().status, ipr::FrameStatus::completed);
    XCTAssertGreaterThan(reported.back().atlasBytes, atlasBytes);
    [root addSublayer:kept];
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 4u);
    XCTAssertEqual(reported.back().status, ipr::FrameStatus::completed);
    IPRAssertPixel(output, 24, 8, IPRBlue, 0.02f);
    IPRAssertPixel(output, 8, 8, IPRRed, 0.02f);
    IPRAssertPixel(output, 160, 160, IPRGreen, 0.02f);
    [harness.renderer _setFrameMetricsHandler:nullptr];
}

// A pass an external filter leaves open on its context is ended when the filter returns: it was
// encoded immediately, so the frame continues and is submitted, and the renderer's passes after it
// draw where they would without it.
- (void)testExternalFilterPassLeftOpenIsEndedAndTheFrameContinues {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 32, 32);
    IPRLayer *group = [IPRLayer new];
    group.frame = CGRectMake(0, 0, 16, 16);
    [group addSublayer:solid(CGRectMake(0, 0, 16, 16))];
    IPROpenPassFilter *filter = [IPROpenPassFilter new];
    group.filters = @[ filter ];
    [root addSublayer:group];
    [root addSublayer:solid(CGRectMake(16, 16, 16, 16), IPRBlue)];
    IPRControllableOutput *output = [IPRControllableOutput new];
    IPRTestHarness *harness = [self harnessWithRoot:root output:output waits:YES];
    std::vector<ipr::FrameMetrics> reported;
    [harness.renderer _setFrameMetricsHandler:[&reported](const ipr::FrameMetrics &metrics) {
        reported.push_back(metrics);
    }];
    [harness.renderer renderIfNeeded];
    XCTAssertTrue(filter.leftPassOpen, @"the filter opened a pass through its context");
    XCTAssertEqual(reported.size(), 1u);
    XCTAssertEqual(reported.back().status, ipr::FrameStatus::completed);
    XCTAssertEqual(output.presentationCount, 1u);
    IPRAssertPixel(output, 8, 8, IPRRed, 0.02f);
    IPRAssertPixel(output, 24, 24, IPRBlue, 0.02f);
    IPRAssertPixel(output, 24, 8, IPRClear, 0.02f);
    [harness.renderer _setFrameMetricsHandler:nullptr];
}

- (void)testInFlightLimitDefersFramesUntilCompletion {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 16, 16));
    IPRTestHarness *harness = [self harnessWithRoot:root output:nil waits:NO];
    auto &renderer = [harness.renderer _cppRenderer];
    std::vector<ipr::FrameMetrics> reported;
    [harness.renderer _setFrameMetricsHandler:[&reported](const ipr::FrameMetrics &metrics) {
        reported.push_back(metrics);
    }];
    id<MTLCommandQueue> queue = [harness.device newCommandQueue];
    std::vector<ipr::metal::PendingSubmission> held;
    held.push_back(renderer.frameSubmissions()->beginSubmission([queue commandBuffer]));
    held.push_back(renderer.frameSubmissions()->beginSubmission([queue commandBuffer]));
    XCTAssertFalse(renderer.canSubmitFrame());
    [harness.renderer setNeedsRedraw];
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(reported.size(), 1u);
    XCTAssertEqual(reported[0].status, ipr::FrameStatus::skipped);
    XCTAssertTrue(renderer.needsRedraw());
    XCTAssertEqual(harness.output.frameCount, 0u);
    // Committing the placeholders completes them; completion frees the slots before the renderer
    // processes the records.
    for (auto &pending : held) {
        pending.commit();
    }
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:5];
    while (renderer.frameSubmissions()->inFlightCount() > 0 && deadline.timeIntervalSinceNow > 0) {
        [NSThread sleepForTimeInterval:0.001];
    }
    XCTAssertTrue(renderer.canSubmitFrame());
    XCTAssertEqual(renderer.frameSubmissions()->recordCount(), 2u, @"the completed records await processing");
    [harness.renderer waitForOutstandingFrames];
    XCTAssertTrue(renderer.canSubmitFrame());
    [harness.renderer renderIfNeeded];
    [harness.renderer waitForOutstandingFrames];
    XCTAssertEqual(harness.output.frameCount, 1u);
    XCTAssertEqual(reported.back().status, ipr::FrameStatus::completed);
    [harness.renderer _setFrameMetricsHandler:nullptr];
}

- (void)testStaticSceneOutcomeIsProcessedWithoutAnotherRedraw {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 16, 16));
    IPRTestHarness *harness = [self harnessWithRoot:root output:nil waits:NO];
    auto &renderer = [harness.renderer _cppRenderer];
    std::vector<ipr::FrameMetrics> reported;
    [harness.renderer _setFrameMetricsHandler:[&reported](const ipr::FrameMetrics &metrics) {
        reported.push_back(metrics);
    }];
    XCTestExpectation *completion = [self expectationWithDescription:@"completion handler"];
    completion.assertForOverFulfill = NO;
    harness.renderer.frameCompletionHandler = ^{
        [completion fulfill];
    };
    [harness render];
    XCTAssertTrue(reported.empty(), @"a committed frame reports only once its outcome is known");
    [self waitForExpectations:@[completion] timeout:5];
    XCTAssertFalse(renderer.needsRedraw());
    // Nothing requested a redraw; processing alone publishes the last frame.
    [harness.renderer processCompletedFrames];
    XCTAssertEqual(reported.size(), 1u);
    XCTAssertEqual(reported[0].status, ipr::FrameStatus::completed);
    XCTAssertEqual([harness.renderer _lastFrameMetrics].submission, reported[0].submission);

    // A failed outcome recovers and requests a redraw, again without an external redraw request.
    id<MTLCommandQueue> queue = [harness.device newCommandQueue];
    id<MTLCommandBuffer> placeholder = [queue commandBuffer];
    auto pending = renderer.frameSubmissions()->beginSubmission(placeholder);
    renderer.frameSubmissions()->recordCompletion(pending.submission(), false, CACurrentMediaTime(), 0, 0);
    pending.commit();
    [placeholder waitUntilCompleted];
    [harness.renderer processCompletedFrames];
    XCTAssertTrue(renderer.needsRedraw(), @"a GPU failure requests a redraw of the static scene");
    XCTAssertEqual(renderer.frameSubmissions()->inFlightCount(), 0u);
    [harness.renderer renderIfNeeded];
    [harness.renderer waitForOutstandingFrames];
    XCTAssertEqual(reported.back().status, ipr::FrameStatus::completed);
    XCTAssertEqual(reported.back().rasterCacheHits, 0u);
    IPRAssertPixel(harness.output, 4, 4, simd_make_float4(1, 0, 0, 1), 0.01f);
    harness.renderer.frameCompletionHandler = nil;
    [harness.renderer _setFrameMetricsHandler:nullptr];
}

- (void)testDeallocationWithAnOutstandingFrameDoesNotWait {
    IPR_REQUIRE_METAL();
    __block BOOL completed = NO;
    @autoreleasepool {
        IPRLayer *root = solid(CGRectMake(0, 0, 512, 512));
        IPRTestHarness *harness = [self harnessWithRoot:root output:nil waits:NO];
        harness.renderer.frameCompletionHandler = ^{
            completed = YES;
        };
        [harness render];
        // The renderer goes away while its frame may still execute; the callback must not crash.
    }
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:2];
    while (!completed && deadline.timeIntervalSinceNow > 0) {
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
}

- (void)testResizeBetweenAsynchronousFrames {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 16, 16));
    IPRTestHarness *harness = [self harnessWithRoot:root output:nil waits:NO];
    IPRTestOutput *first = [IPRTestOutput new];
    IPRTestOutput *second = [IPRTestOutput new];
    harness.renderer.output = first;
    [harness.renderer setNeedsRedraw];
    [harness.renderer renderIfNeeded];
    harness.renderer.output = second;
    harness.renderer.renderScale = 2;
    [harness.renderer renderIfNeeded];
    [harness.renderer waitForOutstandingFrames];
    XCTAssertEqual(first.texture.width, 16u);
    XCTAssertEqual(second.texture.width, 32u);
    IPRAssertPixel(first, 4, 4, simd_make_float4(1, 0, 0, 1), 0.01f);
    IPRAssertPixel(second, 20, 20, simd_make_float4(1, 0, 0, 1), 0.01f);
}

- (void)testSwitchingToWaitingDrainsOutstandingFrames {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 16, 16));
    IPRTestHarness *harness = [self harnessWithRoot:root output:nil waits:NO];
    [harness render];
    harness.renderer.waitsForCompletion = YES;
    auto &renderer = [harness.renderer _cppRenderer];
    XCTAssertEqual(renderer.frameSubmissions()->inFlightCount(), 0u);
    XCTAssertEqual([harness.renderer _lastFrameMetrics].status, ipr::FrameStatus::completed);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].status, ipr::FrameStatus::completed);
    XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].waitMS, 0.0);
}

- (void)testAsynchronousFramesMatchSynchronousPixels {
    IPR_REQUIRE_METAL();
    IPRLayer *group = nil;
    IPRLayer *root = [self cachedRootWithGroup:&group leaf:nullptr];
    IPRTestHarness *synchronous = [self harnessWithRoot:root output:nil waits:YES];
    NSData *expectedFirst = [[[synchronous render] readback] copy];
    group.opacity = 0.25;
    NSData *expectedSecond = [[[synchronous render] readback] copy];
    group.opacity = 0.5;

    IPRTestHarness *asynchronous = [self harnessWithRoot:root output:nil waits:NO];
    IPRTestOutput *first = [IPRTestOutput new];
    IPRTestOutput *second = [IPRTestOutput new];
    asynchronous.renderer.output = first;
    [asynchronous.renderer setNeedsRedraw];
    [asynchronous.renderer renderIfNeeded];
    asynchronous.renderer.output = second;
    group.opacity = 0.25;
    [asynchronous.renderer renderIfNeeded];
    [asynchronous.renderer waitForOutstandingFrames];
    XCTAssertEqualObjects([first readback], expectedFirst, @"the first frame is intact although the second reused pooled textures");
    XCTAssertEqualObjects([second readback], expectedSecond);
}

@end
