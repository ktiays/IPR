//
//  Created by ktiays on 2026/9/21.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "Bridge/IPRLayerRenderer+Private.h"
#include "Metal/LayerRenderer.h"
#import "Bridge/IPRLayer+Private.h"
#include "Scene/ColorAddFilter.h"
#include "Scene/MultiplyColorFilter.h"
#include "Scene/ColorBrightnessFilter.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include <cmath>

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRLayerImageContent.h"
#import "include/IPRLayerOutput.h"
#import "include/IPRLayerOutputContent.h"
#import "include/IPRPortalLayer.h"
#import "include/IPRDisplacementMapFilter.h"

@interface IPROpacityResourceImage : IPRLayerImageContent
@property NSUInteger standaloneRequests;
@property NSUInteger atlasWrites;
@end

@implementation IPROpacityResourceImage

- (id<MTLTexture>)standaloneTextureForTargetPixelSize:(CGSize)size inContext:(IPRRenderContext *)context {
    ++_standaloneRequests;
    return [super standaloneTextureForTargetPixelSize:size inContext:context];
}

- (BOOL)renderContentToTexture:(id<MTLTexture>)texture
                     atlasRect:(CGRect)rect
                     inContext:(IPRRenderContext *)context {
    ++_atlasWrites;
    return [super renderContentToTexture:texture atlasRect:rect inContext:context];
}

@end

static IPROpacityResourceImage *resourceImage() {
    CGImageRef image = IPRCreateTestImage(64, 64, IPRTestImageGradient);
    IPROpacityResourceImage *content = [[IPROpacityResourceImage alloc] initWithCGImage:image];
    CGImageRelease(image);
    return content;
}

static IPRLayer *solid(CGRect frame, simd_float4 color = IPRRed) {
    IPRLayer *layer = [IPRLayer new];
    layer.frame = frame;
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:color];
    return layer;
}

@interface IPROpacityCullTests : XCTestCase
@end

@implementation IPROpacityCullTests

- (NSData *)renderRoot:(IPRLayer *)root threshold:(double)threshold metrics:(ipr::FrameMetrics *)metrics {
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness.renderer _cppRenderer].setOpacityCullThreshold(threshold);
    NSData *pixels = [[[harness render] readback] copy];
    if (metrics) {
        *metrics = [harness.renderer _lastFrameMetrics];
    }
    return pixels;
}

- (void)testInvisibleColorSubtreeIsSkippedWithoutChangingPixels {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64), IPRBlue);
    IPRLayer *group = [IPRLayer new];
    group.frame = root.frame;
    group.opacity = 0;
    IPRLayer *blurred = solid(CGRectMake(8, 8, 32, 32));
    IPRBlurFilter *blur = [IPRBlurFilter new];
    blur.radius = 4;
    blurred.filters = @[blur];
    [group addSublayer:blurred];
    [root addSublayer:group];
    ipr::FrameMetrics reference;
    ipr::FrameMetrics culled;
    NSData *expected = [self renderRoot:root threshold:-1 metrics:&reference];
    NSData *actual = [self renderRoot:root threshold:0 metrics:&culled];
    XCTAssertEqualObjects(actual, expected);
    XCTAssertEqual(reference.culledSubtrees, 0u);
    XCTAssertEqual(culled.culledSubtrees, 1u);
    XCTAssertLessThan(culled.filterApplications, reference.filterApplications);
    XCTAssertLessThan(culled.offscreenGroups, reference.offscreenGroups);
}

- (void)testSubtreeReadByAnOutsideConsumerIsNotCulled {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64), IPRBlue);
    IPRLayer *hidden = [IPRLayer new];
    hidden.frame = root.frame;
    hidden.opacity = 0;
    IPRLayer *mask = solid(CGRectMake(8, 8, 32, 32));
    [hidden addSublayer:mask];
    IPRLayer *consumer = solid(root.frame, IPRRed);
    IPRDisplacementMapFilter *displacement = [IPRDisplacementMapFilter new];
    displacement.map = mask;
    consumer.filters = @[ displacement ];
    [root addSublayer:hidden];
    [root addSublayer:consumer];
    ipr::FrameMetrics culled;
    NSData *expected = [self renderRoot:root threshold:-1 metrics:nullptr];
    NSData *actual = [self renderRoot:root threshold:0 metrics:&culled];
    XCTAssertEqualObjects(actual, expected);
    XCTAssertEqual(culled.culledSubtrees, 0u, @"a subtree whose result feeds a filter elsewhere stays rendered");
}

- (void)testInvisibleSubtreeWhoseSourceIsConsumedInsideIsSkipped {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64), IPRBlue);
    IPRLayer *material = solid(root.frame, IPRRed);
    material.opacity = 0;
    IPRLayer *mask = solid(CGRectMake(8, 8, 32, 32));
    IPRDisplacementMapFilter *displacement = [IPRDisplacementMapFilter new];
    displacement.map = mask;
    material.filters = @[ displacement ];
    [material addSublayer:mask];
    [root addSublayer:material];
    ipr::FrameMetrics culled;
    NSData *expected = [self renderRoot:root threshold:-1 metrics:nullptr];
    NSData *actual = [self renderRoot:root threshold:0 metrics:&culled];
    XCTAssertEqualObjects(actual, expected);
    XCTAssertEqual(culled.culledSubtrees, 1u, @"a source consumed only inside the invisible subtree is skipped with it");
}

- (void)testInvisibleBackdropDoesNotCreateAncestorCaptureGroups {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64), IPRBlue);
    IPRLayer *group = [IPRLayer new];
    group.frame = root.frame;
    group.clipToBounds = YES;
    group.cornerRadius = 8;
    IPRBackdropLayer *glass = [IPRBackdropLayer new];
    glass.frame = root.frame;
    glass.opacity = 0;
    [group addSublayer:glass];
    [group addSublayer:solid(CGRectMake(8, 8, 32, 32))];
    [root addSublayer:group];
    ipr::FrameMetrics reference;
    ipr::FrameMetrics culled;
    NSData *expected = [self renderRoot:root threshold:-1 metrics:&reference];
    NSData *actual = [self renderRoot:root threshold:0 metrics:&culled];
    XCTAssertEqualObjects(actual, expected);
    XCTAssertEqual(culled.culledSubtrees, 1u);
    XCTAssertLessThan(culled.offscreenGroups, reference.offscreenGroups);
}

- (void)testColorIdentityPredicatesAndRoutingMatchNoFilters {
    IPR_REQUIRE_METAL();
    auto add = std::make_shared<ipr::ColorAddFilter>();
    auto multiply = std::make_shared<ipr::MultiplyColorFilter>();
    auto brightness = std::make_shared<ipr::ColorBrightnessFilter>();
    XCTAssertTrue(add->isIdentity());
    add->setColor({0, 0, 0, 1});
    XCTAssertTrue(add->isIdentity());
    add->setColor({1, 0, 0, 0});
    XCTAssertTrue(add->isIdentity());
    add->setColor({1, 0, 0, 0.001f});
    XCTAssertFalse(add->isIdentity());
    add->setColor({0, 0, 0, 0});
    XCTAssertTrue(multiply->isIdentity());
    multiply->setColor({1, 1, 1, 0.999f});
    XCTAssertFalse(multiply->isIdentity());
    multiply->setColor({1, 1, 1, 1});
    XCTAssertTrue(brightness->isIdentity());
    brightness->setAmount(0.001);
    XCTAssertFalse(brightness->isIdentity());
    brightness->setAmount(0);
    // A filter with no effect prepares no node: the layer draws the
    // bytes it draws without filters, with no group and no filter node.
    for (const auto &identity : std::vector<std::shared_ptr<ipr::Filter>>{add, multiply, brightness}) {
        IPRLayer *root = solid(CGRectMake(0, 0, 96, 96), IPRBlue);
        IPRLayer *image = [IPRLayer new];
        image.frame = CGRectMake(16, 16, 64, 64);
        image.content = resourceImage();
        [root addSublayer:image];
        ipr::FrameMetrics reference;
        NSData *expected = [self renderRoot:root threshold:0 metrics:&reference];
        [image _cppLayer]->setFilters({identity});
        ipr::FrameMetrics optimized;
        NSData *actual = [self renderRoot:root threshold:0 metrics:&optimized];
        XCTAssertEqualObjects(actual, expected);
        XCTAssertEqual(optimized.offscreenGroups, reference.offscreenGroups);
        XCTAssertEqual(optimized.filterApplications, 0u);
    }
}

- (void)testTransparentOpacityPairUsesExactCutoffAndFinalFilterGuard {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64), IPRBlue);
    IPRLayer *child = solid(CGRectMake(8, 8, 32, 32), IPRRed);
    [root addSublayer:child];
    auto pair = std::make_shared<ipr::OpacityPairFilter>();
    [child _cppLayer]->setFilters({pair});
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness.renderer _setRasterCacheEnabled:NO];
    const float cutoff = ipr::OpacityPairFilter::kTransparentAmount;
    for (const double amount :
         {double(std::nextafter(cutoff, 0.0f)),
          double(cutoff),
          std::nextafter(double(cutoff), 1.0),
          double(std::nextafter(cutoff, 1.0f)),
          1.0}) {
        pair->setAmount(amount);
        NSData *actual = [[[harness render] readback] copy];
        const auto metrics = [harness.renderer _lastFrameMetrics];
        const bool empty = static_cast<float>(amount) > cutoff;
        XCTAssertEqual(pair->producesTransparentOutput(), empty);
        XCTAssertEqual(metrics.culledSubtrees > 0, empty);
        XCTAssertEqualObjects(actual, [self renderRoot:root threshold:-1 metrics:nullptr]);
    }
    // A later matrix restores opaque red from the transparent result.
    auto restore = std::make_shared<ipr::ColorMatrixFilter>();
    ipr::ColorMatrix matrix{};
    matrix.m15 = 1;
    matrix.m45 = 1;
    restore->setColorMatrix(matrix);
    [child _cppLayer]->setFilters({pair, restore});
    NSData *actual = [[[harness render] readback] copy];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].culledSubtrees, 0u);
    XCTAssertEqualObjects(actual, [self renderRoot:root threshold:-1 metrics:nullptr]);
    // Returning across the cutoff must restore the visible route in this same renderer.
    [child _cppLayer]->setFilters({pair});
    pair->setAmount(0.5);
    actual = [[[harness render] readback] copy];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].culledSubtrees, 0u);
    XCTAssertEqualObjects(actual, [self renderRoot:root threshold:-1 metrics:nullptr]);
}

- (void)testDeadResourcesStayUnpreparedAndRefreshWhenVisible {
    IPR_REQUIRE_METAL();
    for (auto filter : {IPRLayerContentFilterLinear, IPRLayerContentFilterTrilinear}) {
        IPRLayer *root = solid(CGRectMake(0, 0, 64, 64), IPRBlue);
        IPRLayer *group = [IPRLayer new];
        group.frame = root.frame;
        group.opacity = 0;
        IPRLayer *image = [IPRLayer new];
        image.frame = CGRectMake(8, 8, 16, 16);
        IPROpacityResourceImage *content = resourceImage();
        image.content = content;
        image.minificationFilter = filter;
        [group addSublayer:image];
        [root addSublayer:group];
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
        [harness.renderer _setRecordsFrameMetrics:YES];
        [harness.renderer _setRasterCacheEnabled:NO];
        NSData *hidden = [[[harness render] readback] copy];
        XCTAssertEqual(content.standaloneRequests, 0u);
        XCTAssertEqual(content.atlasWrites, 0u);
        group.opacity = 1;
        NSData *visible = [[[harness render] readback] copy];
        XCTAssertNotEqualObjects(visible, hidden);
        XCTAssertGreaterThan(content.standaloneRequests + content.atlasWrites, 0u);
        XCTAssertEqualObjects(visible, [self renderRoot:root threshold:-1 metrics:nullptr]);

        group.opacity = 0;
        content.standaloneRequests = 0;
        content.atlasWrites = 0;
        XCTAssertEqualObjects([[harness render] readback], hidden);
        XCTAssertEqual(content.standaloneRequests, 0u);
        XCTAssertEqual(content.atlasWrites, 0u);
        group.opacity = 1;
        XCTAssertEqualObjects([[harness render] readback], visible);
        if (filter == IPRLayerContentFilterTrilinear) {
            XCTAssertGreaterThan(
                content.standaloneRequests,
                0u,
                @"visible mipmapped content requests its standalone resource again"
            );
            XCTAssertEqual(content.atlasWrites, 0u, @"mipmapped content does not enter the atlas");
        } else {
            XCTAssertEqual(content.standaloneRequests, 0u);
            XCTAssertEqual(content.atlasWrites, 0u, @"visibility changes retain an unchanged atlas slot");
        }

        group.opacity = 0;
        content.scale = 2;
        [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification
                                                            object:content];
        content.standaloneRequests = 0;
        content.atlasWrites = 0;
        XCTAssertEqualObjects([[harness render] readback], hidden);
        XCTAssertEqual(content.standaloneRequests, 0u);
        XCTAssertEqual(content.atlasWrites, 0u);
        group.opacity = 1;
        NSData *updated = [[[harness render] readback] copy];
        XCTAssertGreaterThan(content.standaloneRequests + content.atlasWrites, 0u);
        XCTAssertEqualObjects(updated, [self renderRoot:root threshold:-1 metrics:nullptr]);
    }
}

- (void)testHiddenMipmappedChildAllowsRasterReuseUntilVisible {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64), IPRBlue);
    IPRLayer *group = [IPRLayer new];
    group.frame = root.frame;
    group.opacity = 0.5;
    [group addSublayer:solid(CGRectMake(0, 0, 40, 40), IPRRed)];
    [group addSublayer:solid(CGRectMake(24, 24, 40, 40), IPRGreen)];
    IPRLayer *image = [IPRLayer new];
    image.frame = CGRectMake(8, 8, 32, 32);
    image.opacity = 0;
    image.minificationFilter = IPRLayerContentFilterTrilinear;
    IPROpacityResourceImage *content = resourceImage();
    image.content = content;
    [group addSublayer:image];
    [root addSublayer:group];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    NSData *hidden = [[[harness render] readback] copy];
    [harness render];
    XCTAssertEqualObjects([[harness render] readback], hidden);
    XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].rasterCacheHits, 0u);
    XCTAssertEqual(content.standaloneRequests, 0u);

    image.opacity = 1;
    NSData *visible = [[[harness render] readback] copy];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].rasterCacheHits, 0u);
    XCTAssertGreaterThan(content.standaloneRequests, 0u);
    XCTAssertNotEqualObjects(visible, hidden);
    XCTAssertEqualObjects(visible, [self renderRoot:root threshold:-1 metrics:nullptr]);

    image.opacity = 0;
    content.standaloneRequests = 0;
    XCTAssertEqualObjects([[harness render] readback], hidden);
    [harness render];
    XCTAssertEqualObjects([[harness render] readback], hidden);
    XCTAssertGreaterThan([harness.renderer _lastFrameMetrics].rasterCacheHits, 0u);
    XCTAssertEqual(content.standaloneRequests, 0u);
}

- (void)testSharedAtlasContentRetainsItsVisibleUse {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64), IPRBlue);
    IPROpacityResourceImage *content = resourceImage();
    IPRLayer *hidden = [IPRLayer new];
    hidden.frame = CGRectMake(0, 0, 24, 24);
    hidden.opacity = 0;
    hidden.content = content;
    IPRLayer *visible = [IPRLayer new];
    visible.frame = CGRectMake(32, 0, 24, 24);
    visible.content = content;
    [root addSublayer:hidden];
    [root addSublayer:visible];
    NSData *actual = [self renderRoot:root threshold:0 metrics:nullptr];
    XCTAssertEqual(content.atlasWrites, 1u);
    XCTAssertEqualObjects(actual, [self renderRoot:root threshold:-1 metrics:nullptr]);
}

- (void)testHiddenOriginalDoesNotSuppressLiveReplayResources {
    IPR_REQUIRE_METAL();
    for (auto filter : {IPRLayerContentFilterLinear, IPRLayerContentFilterTrilinear}) {
        IPRLayer *root = solid(CGRectMake(0, 0, 96, 32), IPRBlue);
        IPRLayer *source = [IPRLayer new];
        source.frame = CGRectMake(0, 0, 24, 24);
        IPROpacityResourceImage *content = resourceImage();
        source.content = content;
        source.minificationFilter = filter;
        [root addSublayer:source];
        IPRPortalLayer *live = [IPRPortalLayer new];
        live.frame = CGRectMake(64, 0, 24, 24);
        live.sourceLayer = source;
        live.hidesSourceLayer = YES;
        [root addSublayer:live];
        NSData *actual = [self renderRoot:root threshold:0 metrics:nullptr];
        if (filter == IPRLayerContentFilterLinear) {
            XCTAssertEqual(content.atlasWrites, 1u);
        } else {
            XCTAssertEqual(content.standaloneRequests, 1u);
        }
        XCTAssertEqualObjects(actual, [self renderRoot:root threshold:-1 metrics:nullptr]);
    }
}

- (void)testHiddenOutputSourceKeepsItsContentResources {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64), IPRBlue);
    IPRLayer *source = [IPRLayer new];
    source.frame = CGRectMake(0, 0, 32, 32);
    source.compositesInParent = NO;
    IPROpacityResourceImage *content = resourceImage();
    source.content = content;
    [root addSublayer:source];
    IPRLayer *reader = [IPRLayer new];
    reader.frame = CGRectMake(32, 0, 32, 32);
    IPRLayerOutput *output = [[IPRLayerOutput alloc] initWithSourceLayer:source
                                                              updateMode:IPRLayerOutputUpdateModeLive];
    reader.content = [[IPRLayerOutputContent alloc] initWithOutput:output];
    [root addSublayer:reader];
    // LayerOutput is renderer-local: compare thresholds on the same renderer.
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRasterCacheEnabled:NO];
    NSData *actual = [[[harness render] readback] copy];
    XCTAssertGreaterThan(content.atlasWrites, 0u);
    [harness.renderer _cppRenderer].setOpacityCullThreshold(-1);
    XCTAssertEqualObjects(actual, [[harness render] readback]);
}

- (void)testMaskUnderInvisibleParentKeepsItsAtlasResource {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64), IPRBlue);
    IPRLayer *hidden = [IPRLayer new];
    hidden.frame = root.frame;
    hidden.opacity = 0;
    IPRLayer *mask = [IPRLayer new];
    mask.frame = root.frame;
    IPROpacityResourceImage *content = resourceImage();
    mask.content = content;
    [hidden addSublayer:mask];
    IPRLayer *reader = solid(root.frame, IPRRed);
    IPRDisplacementMapFilter *filter = [IPRDisplacementMapFilter new];
    filter.map = mask;
    reader.filters = @[ filter ];
    [root addSublayer:hidden];
    [root addSublayer:reader];
    NSData *actual = [self renderRoot:root threshold:0 metrics:nullptr];
    XCTAssertGreaterThan(content.atlasWrites, 0u);
    XCTAssertEqualObjects(actual, [self renderRoot:root threshold:-1 metrics:nullptr]);
}

- (void)testInvisibleDedicatedContentRetainsOnlyCurrentStorage {
    IPR_REQUIRE_METAL();
    IPRLayer *root = solid(CGRectMake(0, 0, 64, 64), IPRBlue);
    IPRLayer *imageLayer = [IPRLayer new];
    imageLayer.frame = CGRectMake(0, 0, 32, 32);
    imageLayer.opacity = 0;
    CGImageRef image = IPRCreateTestImage(4096, 8, IPRTestImageGradient);
    IPROpacityResourceImage *content = [[IPROpacityResourceImage alloc] initWithCGImage:image];
    CGImageRelease(image);
    imageLayer.content = content;
    [root addSublayer:imageLayer];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness render];
    XCTAssertEqual(content.atlasWrites, 0u);
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dedicatedSlots, 0u);
    imageLayer.opacity = 1;
    NSData *expected = [[[harness render] readback] copy];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dedicatedSlots, 1u);
    imageLayer.opacity = 0;
    content.atlasWrites = 0;
    [harness render];
    XCTAssertEqual(content.atlasWrites, 0u);
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dedicatedSlots, 1u);
    [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification
                                                        object:content];
    [harness render];
    XCTAssertEqual(content.atlasWrites, 0u);
    XCTAssertEqual([harness.renderer _lastFrameMetrics].dedicatedSlots, 0u);
    imageLayer.opacity = 1;
    XCTAssertEqualObjects([[harness render] readback], expected);
    XCTAssertEqual(content.atlasWrites, 1u);
}

- (void)testHiddenContentDoesNotRetryFailedAllocationUntilVisible {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *image = [IPRLayer new];
    image.frame = CGRectMake(0, 0, 32, 32);
    IPROpacityResourceImage *content = resourceImage();
    image.content = content;
    [root addSublayer:image];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    auto &renderer = [harness.renderer _cppRenderer];
    renderer.setRasterCacheEnabled(false);
    NSUInteger allocations = 0;
    renderer.setContentTextureAllocator([&](MTLTextureDescriptor *) -> id<MTLTexture> {
        ++allocations;
        return nil;
    });
    [harness render];
    XCTAssertGreaterThan(allocations, 0u);
    XCTAssertEqual(content.atlasWrites, 0u);
    image.opacity = 0;
    allocations = 0;
    [harness render];
    XCTAssertEqual(allocations, 0u);
    XCTAssertEqual(content.atlasWrites, 0u);
    renderer.setContentTextureAllocator(nullptr);
    image.opacity = 1;
    NSData *actual = [[[harness render] readback] copy];
    XCTAssertEqual(content.atlasWrites, 1u);
    XCTAssertEqualObjects(actual, [self renderRoot:root threshold:-1 metrics:nullptr]);
}

@end
