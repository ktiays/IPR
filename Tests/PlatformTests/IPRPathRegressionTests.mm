//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Regression gates for path validity, stroke budgets, representation and cache invalidation.
#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRPath.h"
#import "Bridge/Shapes/IPRPath+Private.h"
#import "Bridge/Shapes/IPRShapeLayer+Private.h"
#include "Metal/Shapes/PathFieldKernel.h"
#include "Path/PathValidity.h"
#include "Path/PathCache.h"
#include "Metal/Shapes/PathSegmentCache.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#include "Support/StrokeReference.h"
#include <thread>

using namespace ipr::path;

/// Exercises device identity and transient allocation failure on single-GPU test machines.
@interface IPRPathUploadDevice : NSObject
@property (nonatomic, strong) id<MTLDevice> backing;
@property (nonatomic) BOOL failAllocation;
@end

@implementation IPRPathUploadDevice
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options {
    return self.failAllocation ? nil : [self.backing newBufferWithLength:length options:options];
}
@end

@interface IPRPathRegressionTests : XCTestCase
@end

@implementation IPRPathRegressionTests

static Data rectangleData(double x = 0) {
    Data d;
    d.moveTo({ x, 0 });
    d.lineTo({ x + 20, 0 });
    d.lineTo({ x + 20, 20 });
    d.lineTo({ x, 20 });
    d.close();
    return d;
}

static double maximumX(const StrokePieces &pieces) {
    double result = -INFINITY;
    for (const auto &polygon : pieces.polygons) {
        for (Vec2 p : polygon) {
            result = std::max(result, p.x);
        }
    }
    return result;
}

- (void)testNestedHoleAndIslandSurvivePreparationAndPublicBoolean {
    Clipper2Lib::Paths64 contours = {
        {{-100, -100}, {1000000100, -100}, {1000000100, 10100}, {-100, 10100}},
        {{0, 0}, {10000, 0}, {10000, 4000}, {1000000000, 4000}, {1000000000, 4001}, {10000, 4001}, {10000, 10000}, {0, 10000}},
        {{2000, 2000}, {8000, 2000}, {8000, 8000}, {2000, 8000}}
    };
    std::reverse(contours[1].begin(), contours[1].end());
    IPRPath *path = [IPRPath new];
    for (const auto &polygon : contours) {
        [path moveToPoint:CGPointMake(polygon[0].x / 2048.0, polygon[0].y / 2048.0)];
        for (size_t i = 1; i < polygon.size(); ++i) {
            [path addLineToPoint:CGPointMake(polygon[i].x / 2048.0, polygon[i].y / 2048.0)];
        }
        [path closeSubpath];
    }
    TopologyRequest request;
    auto topology = prepareTopology([path _data], 1, request, PreparationPolicy());
    XCTAssertTrue(topology->ok, @"%s", topology->diagnostic.c_str());
    auto fill = topology->fill;
    auto united = topology->unionSet;
    XCTAssertTrue(ipr::polygon::validatePolygons(fill).valid());
    XCTAssertTrue(ipr::polygon::validatePolygons(united).valid());
    XCTAssertEqual(fill.size(), 3u);
    NSError *error = nil;
    IPRPath *outline = [path simplifiedWithFillRule:IPRPathFillRuleNonZero tolerance:1.0 / 128 error:&error];
    XCTAssertNotNil(outline, @"%@", error);
    if (outline) {
        Quantizer q;
        XCTAssertTrue(Quantizer::forTolerance(1.0 / 128, 500000, q));
        auto polygons = q.toGrid(flattenForFill([outline _data], FlattenPolicy()));
        XCTAssertTrue(ipr::polygon::validatePolygons(polygons).valid());
        XCTAssertEqual(polygons.size(), 3u);
    }
}

- (void)testCuspStrokeIsIndependentOfExplicitSubdivision {
    Data curve;
    curve.moveTo({ 0, 0 });
    curve.quadTo({ 2, 0 }, { 0, 0 });
    Data split;
    split.moveTo({ 0, 0 });
    split.lineTo({ 1, 0 });
    split.lineTo({ 0, 0 });
    for (LineJoin join : { LineJoin::Miter, LineJoin::Bevel, LineJoin::Round }) {
        StrokeStyle style;
        style.width = 0.2;
        style.join = join;
        auto a = strokePath(curve, style, StrokeOptions());
        auto b = strokePath(split, style, StrokeOptions());
        XCTAssertTrue(a.ok, @"%s", a.diagnostic.c_str());
        XCTAssertTrue(b.ok, @"%s", b.diagnostic.c_str());
        Quantizer q;
        XCTAssertTrue(Quantizer::forTolerance(StrokeOptions().sagitta, 2, q));
        auto polygonsA = Clipper2Lib::Union(q.toGrid(a.polygons), Clipper2Lib::FillRule::NonZero);
        auto polygonsB = Clipper2Lib::Union(q.toGrid(b.polygons), Clipper2Lib::FillRule::NonZero);
        XCTAssertTrue(ipr::polygon::validatePolygons(polygonsA).valid());
        XCTAssertTrue(ipr::polygon::validatePolygons(polygonsB).valid());
        XCTAssertTrue(Clipper2Lib::Xor(polygonsA, polygonsB, Clipper2Lib::FillRule::NonZero).empty());
        XCTAssertEqualWithAccuracy(maximumX(a), maximumX(b), 1.0 / 2048);
        const bool round = join == LineJoin::Round;
        XCTAssertEqual(iprtest::referenceStrokeContains(curve, style, { 1.05, 0 }), round);
        XCTAssertEqual(iprtest::referenceStrokeContains(split, style, { 1.05, 0 }), round);
        if (!round) {
            XCTAssertLessThanOrEqual(maximumX(a), 1.0);
        }
    }
}

- (void)testRoundArcHonoursSmallPublicToleranceAndResourceLimit {
    IPRPath *dot = [IPRPath new];
    [dot moveToPoint:CGPointZero];
    [dot addLineToPoint:CGPointZero];
    IPRPathStrokeStyle *style = [[IPRPathStrokeStyle alloc] initWithWidth:200 lineJoin:IPRPathLineJoinRound
                                                               lineCap:IPRPathLineCapRound miterLimit:10];
    NSError *error = nil;
    IPRPath *outline = [dot strokedOutlineWithStyle:style tolerance:1e-6 error:&error];
    XCTAssertNotNil(outline, @"%@", error);
    if (outline) {
        auto polygons = flattenForFill([outline _data], FlattenPolicy());
        XCTAssertEqual(polygons.size(), 1u);
        double worst = 0;
        for (const auto &polygon : polygons) {
            for (size_t i = 0; i < polygon.size(); ++i) {
                Vec2 midpoint = (polygon[i] + polygon[(i + 1) % polygon.size()]) * 0.5;
                worst = std::max(worst, std::fabs(100.0 - midpoint.length()));
            }
        }
        XCTAssertLessThanOrEqual(worst, 1e-6);
    }
    error = nil;
    XCTAssertNil([dot strokedOutlineWithStyle:style tolerance:1e-10 error:&error]);
    XCTAssertEqual(error.code, IPRPathErrorPrecisionUnattainable);
    XCTAssertTrue([error.localizedDescription containsString:@"limit"]);
}

- (void)testLongThinButtStrokeIsNotEmpty {
    IPRPath *path = [IPRPath new];
    [path moveToPoint:CGPointZero];
    [path addLineToPoint:CGPointMake(1e9, 0)];
    NSError *error = nil;
    IPRPath *outline = [path strokedOutlineWithStyle:[[IPRPathStrokeStyle alloc] initWithWidth:0.1]
                                         tolerance:0.01 error:&error];
    XCTAssertNotNil(outline, @"%@", error);
    XCTAssertFalse(outline.empty);
    XCTAssertEqualWithAccuracy(outline.boundingBox.size.width, 1e9, 0.001);
    XCTAssertEqualWithAccuracy(outline.boundingBox.size.height, 0.1, 0.001);
    TopologyRequest request;
    request.fill = false;
    request.stroke = true;
    request.strokeStyle.width = 0.1;
    auto topology = prepareTopology([path _data], 1, request, PreparationPolicy());
    XCTAssertTrue(topology->ok, @"%s", topology->diagnostic.c_str());
    XCTAssertFalse(topology->empty);
    auto stroke = topology->stroke;
    XCTAssertTrue(ipr::polygon::validatePolygons(stroke).valid());
}

- (void)testEuclideanRepresentationErrorBoundsVerticesAndDistance {
    PathTopology topology;
    topology.quantizer.scale = 2048;
    topology.unionSet = {{{16777217, 16777217}, {16779265, 16777217}, {16779265, 16779265}, {16777217, 16779265}}};
    auto buffer = materializeSegments(topology, { 0, 0 }, true);
    Vec2 original = topology.quantizer.fromGrid(topology.unionSet[0][0]);
    Vec2 rounded{ buffer.segments[0].a.x, buffer.segments[0].a.y };
    Vec2 sample{ 8191.5, 8191.5 };
    XCTAssertLessThanOrEqual((original - rounded).length(), buffer.storageErrorPixels);
    XCTAssertLessThanOrEqual(std::fabs((original - sample).length() - (rounded - sample).length()), buffer.storageErrorPixels + 1e-12);
    XCTAssertGreaterThan(buffer.storageErrorPixels, 0.00069);
}

- (void)testCoverageOfTranslatedSlantedEdgesAndIdenticalSets {
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    std::unique_ptr<ipr::metal::PathFieldKernel> kernel = std::make_unique<ipr::metal::PathFieldKernel>(std::make_shared<ipr::metal::ShaderResources>(device));
    id<MTLCommandQueue> queue = [device newCommandQueue];
    for (int y : { 0, 16, 256, 1024, 4096 }) {
        std::vector<ipr::shader::PathSegment> segments;
        simd_float2 vertices[] = {{-100, y + 0.125f}, {100, y + 0.875f}, {100, y + 3.0f}, {-100, y + 3.0f}};
        for (uint32_t set : { (uint32_t)ipr::shader::PathFieldSetFill, (uint32_t)ipr::shader::PathFieldSetStroke }) {
            for (int i = 0; i < 4; ++i) {
                segments.push_back({ vertices[i], vertices[(i + 1) % 4], set, 0 });
            }
        }
        id<MTLBuffer> buffer = [device newBufferWithBytes:segments.data() length:segments.size() * sizeof(ipr::shader::PathSegment)
                                                 options:MTLResourceStorageModeShared];
        ipr::shader::PathFieldParams params = {};
        params.width = 16;
        params.height = y + 4;
        params.segmentCount = static_cast<uint32_t>(segments.size());
        params.mode = ipr::shader::PathFieldModeCoverage;
        params.fillColor = { 1, 0, 0, 1 };
        params.strokeColor = { 0, 0.5, 0, 0.5 };
        MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA32Float
                                                                                    width:params.width height:params.height mipmapped:NO];
        desc.storageMode = MTLStorageModeShared;
        desc.usage = MTLTextureUsageShaderWrite;
        id<MTLTexture> texture = [device newTextureWithDescriptor:desc];
        id<MTLCommandBuffer> cb = [queue commandBuffer];
        XCTAssertTrue(kernel->encode(buffer, params, texture, cb));
        [cb commit];
        [cb waitUntilCompleted];
        XCTAssertEqual(cb.status, MTLCommandBufferStatusCompleted);
        simd_float4 pixel;
        [texture getBytes:&pixel bytesPerRow:sizeof(pixel) fromRegion:MTLRegionMake2D(0, y, 1, 1) mipmapLevel:0];
        XCTAssertEqualWithAccuracy(pixel.w, 0.498125, 1e-5, @"y=%d", y);
        XCTAssertEqualWithAccuracy(pixel.x, 0.2490625, 1e-5, @"y=%d", y);
        XCTAssertEqualWithAccuracy(pixel.y, 0.2490625, 1e-5, @"y=%d", y);
    }
}

- (void)testTopologyCacheIdentityLRUFailureAndConcurrentSharing {
    PathTopologyCache cache;
    Data a = rectangleData();
    Data b = rectangleData(50);
    TopologyRequest request;
    PreparationPolicy policy;
    auto one = cache.get(a, 1, 5, 1, request, policy);
    auto two = cache.get(a, 1, 5, 2, request, policy);
    XCTAssertTrue(cache.get(a, 1, 5, 1, request, policy) == one);
    XCTAssertTrue(cache.get(a, 1, 5, 2, request, policy) == two);
    XCTAssertEqual(cache.preparationCount(), 2u);
    auto other = cache.get(b, 2, 5, 2, request, policy);
    XCTAssertNotEqual(other->boundsMin.x, two->boundsMin.x);
    XCTAssertEqual(cache.entryCount(), 2u);
    XCTAssertTrue(cache.get(a, 1, 5, 1, request, policy) != one);
    XCTAssertEqual(cache.preparationCount(), 4u);
    Data invalid = a;
    invalid.points[0].x = NAN;
    auto failure = cache.get(invalid, 3, 1, 1, request, policy);
    XCTAssertFalse(failure->ok);
    XCTAssertTrue(cache.get(invalid, 3, 1, 1, request, policy) == failure);
    XCTAssertEqual(cache.preparationCount(), 5u);
    auto restored = cache.get(a, 4, 1, 1, request, policy);
    XCTAssertTrue(restored->ok);
    size_t before = cache.preparationCount();
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&] {
            cache.get(a, 4, 1, 2, request, policy);
        });
    }
    for (auto &thread : threads) {
        thread.join();
    }
    XCTAssertEqual(cache.preparationCount(), before + 1);
    Data empty;
    auto emptyTopology = cache.get(empty, 5, 1, 1, request, policy);
    XCTAssertTrue(emptyTopology->ok);
    XCTAssertTrue(emptyTopology->empty);
    before = cache.preparationCount();
    XCTAssertTrue(cache.get(empty, 5, 1, 1, request, policy) == emptyTopology);
    XCTAssertEqual(cache.preparationCount(), before);
}

- (void)testSegmentLRUAndOutstandingGPUBufferLifetime {
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    auto topology = prepareTopology(rectangleData(), 1, TopologyRequest(), PreparationPolicy());
    ipr::metal::PathSegmentCache cache;
    auto first = cache.entryForTopology(topology, { 0, 0 }, true);
    id<MTLBuffer> buffer = cache.bufferForEntry(first, device);
    XCTAssertNotNil(buffer);
    auto second = cache.entryForTopology(topology, { 1, 0 }, true);
    XCTAssertTrue((cache.entryForTopology(topology, { 0, 0 }, true) == first));
    XCTAssertTrue(cache.bufferForEntry(first, device) == buffer);
    XCTAssertEqual(cache.materializationCount(), 2u);
    XCTAssertEqual(cache.uploadCount(), 1u);
    cache.entryForTopology(topology, { 2, 0 }, true);
    XCTAssertEqual(cache.entryCount(), 2u);
    XCTAssertTrue((cache.entryForTopology(topology, { 1, 0 }, true) != second));
    // Encode use of the old buffer, evict its cache entry, then submit: ownership remains valid.
    id<MTLCommandQueue> queue = [device newCommandQueue];
    id<MTLCommandBuffer> cb = [queue commandBuffer];
    id<MTLBuffer> copy = [device newBufferWithLength:buffer.length options:MTLResourceStorageModeShared];
    NSData *expected = [NSData dataWithBytes:buffer.contents length:buffer.length];
    id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
    [blit copyFromBuffer:buffer sourceOffset:0 toBuffer:copy destinationOffset:0 size:buffer.length];
    [blit endEncoding];
    cache.clear();
    first.reset();
    buffer = nil;
    [cb commit];
    // Submit several replacement entries before waiting for any frame. Their buffers
    // must remain distinct even as the two-entry LRU evicts each predecessor.
    NSMutableArray<id<MTLCommandBuffer>> *frames = [NSMutableArray array];
    NSMutableArray<id<MTLBuffer>> *copies = [NSMutableArray array];
    NSMutableArray<NSData *> *bytes = [NSMutableArray array];
    for (int i = 0; i < 4; ++i) {
        @autoreleasepool {
            auto entry = cache.entryForTopology(topology, { 10.0 + i, 0 }, true);
            id<MTLBuffer> input = cache.bufferForEntry(entry, device);
            id<MTLBuffer> output = [device newBufferWithLength:input.length options:MTLResourceStorageModeShared];
            [bytes addObject:[NSData dataWithBytes:input.contents length:input.length]];
            id<MTLCommandBuffer> frame = [queue commandBuffer];
            id<MTLBlitCommandEncoder> encoder = [frame blitCommandEncoder];
            [encoder copyFromBuffer:input sourceOffset:0 toBuffer:output destinationOffset:0 size:input.length];
            [encoder endEncoding];
            [frame commit];
            [frames addObject:frame];
            [copies addObject:output];
        }
    }
    cache.clear();
    [cb waitUntilCompleted];
    XCTAssertEqual(cb.status, MTLCommandBufferStatusCompleted);
    XCTAssertEqual(memcmp(copy.contents, expected.bytes, expected.length), 0);
    for (NSUInteger i = 0; i < frames.count; ++i) {
        [frames[i] waitUntilCompleted];
        XCTAssertEqual(frames[i].status, MTLCommandBufferStatusCompleted);
        XCTAssertEqual(memcmp(copies[i].contents, bytes[i].bytes, bytes[i].length), 0);
    }
    auto invalid = cache.entryForTopology(topology, { NAN, 0 }, true);
    XCTAssertTrue(invalid->diagnostic.has_value());
    XCTAssertNil(cache.bufferForEntry(invalid, device));
    auto overflow = cache.entryForTopology(topology, { 1e100, 1e100 }, true);
    XCTAssertTrue(overflow->diagnostic.has_value());
    XCTAssertNil(cache.bufferForEntry(overflow, device));
}

- (void)testShapeInvalidationReusesGeometryAndUpdatesPixels {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 80, 80);
    IPRShapeLayer *shape = [IPRShapeLayer new];
    shape.frame = root.bounds;
    shape.path = [IPRPath pathWithRect:CGRectMake(10, 10, 20, 20)];
    shape.fillColor = IPRTestColor(IPRRed);
    [root addSublayer:shape];
    IPRShapeLayerContent *content = (id)shape.content;
    IPRTestHarness *one = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRAssertPixel([one render], 20, 20, IPRRed, 1.0 / 255);
    one.renderer.renderScale = 2;
    [one render];
    auto warm = [one.renderer _pathCacheStatisticsForLayer:shape];
    XCTAssertEqual(warm.preparations, 2u);
    XCTAssertEqual(warm.materializations, 2u);
    XCTAssertEqual(warm.uploads, 2u);
    for (int i = 0; i < 4; ++i) {
        shape.fillColor = IPRTestColor(i % 2 == 0 ? IPRGreen : IPRBlue);
        one.renderer.renderScale = 1;
        IPRAssertPixel([one render], 20, 20, simd_make_float4(shape.fillColor.red, shape.fillColor.green, shape.fillColor.blue, shape.fillColor.alpha), 1.0 / 255);
        one.renderer.renderScale = 2;
        IPRAssertPixel([one render], 40, 40, simd_make_float4(shape.fillColor.red, shape.fillColor.green, shape.fillColor.blue, shape.fillColor.alpha), 1.0 / 255);
    }
    auto colors = [one.renderer _pathCacheStatisticsForLayer:shape];
    XCTAssertEqual(colors.preparations, warm.preparations);
    XCTAssertEqual(colors.materializations, warm.materializations);
    XCTAssertEqual(colors.uploads, warm.uploads);
    one.renderer.renderScale = 1;
    shape.bounds = CGRectMake(0, 0, 70, 70);
    [one render];
    XCTAssertEqual([one.renderer _pathCacheStatisticsForLayer:shape].materializations, warm.materializations);
    shape.bounds = CGRectMake(10, 10, 70, 70);
    IPRAssertPixel([one render], 5, 5, simd_make_float4(shape.fillColor.red, shape.fillColor.green, shape.fillColor.blue, shape.fillColor.alpha), 1.0 / 255);
    auto scroll = [one.renderer _pathCacheStatisticsForLayer:shape];
    XCTAssertEqual(scroll.preparations, warm.preparations);
    XCTAssertEqual(scroll.materializations, warm.materializations + 1);
    shape.position = CGPointMake(shape.position.x + 1, shape.position.y);
    shape.opacity = 0.5;
    shape.transform = CATransform3DMakeTranslation(2, 0, 0);
    [one render];
    XCTAssertEqual([one.renderer _pathCacheStatisticsForLayer:shape].materializations, scroll.materializations);
    shape.path = [IPRPath pathWithRect:CGRectMake(40, 40, 20, 20)];
    IPRAssertPixel([one render], 5, 5, IPRClear, 1.0 / 255);
    XCTAssertEqual([one.renderer _pathCacheStatisticsForLayer:shape].preparations, warm.preparations + 1);
}

- (void)testDeviceSwitchAndTransientUploadFailureDoNotReprepareCPUData {
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    auto topology = prepareTopology(rectangleData(), 1, TopologyRequest(), PreparationPolicy());
    ipr::metal::PathSegmentCache cache;
    auto entry = cache.entryForTopology(topology, { 0, 0 }, true);
    id<MTLBuffer> original = cache.bufferForEntry(entry, device);
    IPRPathUploadDevice *other = [IPRPathUploadDevice new];
    other.backing = device;
    other.failAllocation = YES;
    XCTAssertNil(cache.bufferForEntry(entry, (id)other));
    XCTAssertEqual(cache.uploadCount(), 1u);
    XCTAssertTrue(cache.bufferForEntry(entry, device) == original);
    other.failAllocation = NO;
    id<MTLBuffer> uploaded = cache.bufferForEntry(entry, (id)other);
    XCTAssertNotNil(uploaded);
    XCTAssertTrue(uploaded != original);
    XCTAssertTrue(cache.bufferForEntry(entry, (id)other) == uploaded);
    XCTAssertEqual(cache.materializationCount(), 1u);
    XCTAssertEqual(cache.uploadCount(), 2u);
}

- (void)testGeometryStylesInvalidateAndFailureRecovers {
    IPR_REQUIRE_METAL();
    IPRShapeLayer *shape = [IPRShapeLayer new];
    shape.frame = CGRectMake(0, 0, 64, 64);
    IPRPath *path = [IPRPath pathWithRect:CGRectMake(10, 10, 20, 20)];
    shape.path = path;
    shape.fillColor = IPRTestColor(IPRGreen);
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:shape renderScale:1];
    IPRShapeLayerContent *content = (id)shape.content;
    [harness render];
    size_t count = [harness.renderer _pathCacheStatisticsForLayer:shape].preparations;
    shape.fillRule = IPRPathFillRuleEvenOdd;
    [harness render];
    XCTAssertEqual([harness.renderer _pathCacheStatisticsForLayer:shape].preparations, ++count);
    shape.fills = NO;
    shape.stroke = [[IPRPathStrokeStyle alloc] initWithWidth:4];
    shape.strokeColor = IPRTestColor(IPRRed);
    IPRAssertPixel([harness render], 10, 20, IPRRed, 1.0 / 255);
    XCTAssertEqual([harness.renderer _pathCacheStatisticsForLayer:shape].preparations, ++count);
    auto stroke = [harness.renderer _pathCacheStatisticsForLayer:shape];
    shape.strokeColor = IPRTestColor(IPRBlue);
    IPRAssertPixel([harness render], 10, 20, IPRBlue, 1.0 / 255);
    XCTAssertEqual([harness.renderer _pathCacheStatisticsForLayer:shape].materializations, stroke.materializations);
    XCTAssertEqual([harness.renderer _pathCacheStatisticsForLayer:shape].uploads, stroke.uploads);
    IPRPath *invalid = [IPRPath new];
    [invalid moveToPoint:CGPointMake(NAN, 0)];
    [invalid addLineToPoint:CGPointMake(10, 10)];
    shape.path = invalid;
    [harness render];
    XCTAssertEqual(content.ipr_preparationState, IPRRenderStateFailed);
    auto failure = [harness.renderer _pathCacheStatisticsForLayer:shape];
    shape.strokeColor = IPRTestColor(IPRRed);
    [harness render];
    XCTAssertEqual([harness.renderer _pathCacheStatisticsForLayer:shape].preparations, failure.preparations);
    shape.path = path;
    IPRAssertPixel([harness render], 10, 20, IPRRed, 1.0 / 255);
    XCTAssertEqual(content.ipr_preparationState, IPRRenderStateReady);
    XCTAssertEqual([harness.renderer _pathCacheStatisticsForLayer:shape].preparations, failure.preparations + 1);
}

// Color changes reuse segments, origin changes rematerialize them, and alternating between two
// scales re-prepares nothing: the counters are the contract.
- (void)testCacheWorkloadCounters {
    IPR_REQUIRE_METAL();
    IPRShapeLayer *shape = [IPRShapeLayer new];
    shape.frame = CGRectMake(0, 0, 128, 128);
    shape.path = [IPRPath pathWithEllipseInRect:CGRectMake(20, 20, 80, 80)];
    shape.stroke = [[IPRPathStrokeStyle alloc] initWithWidth:4];
    shape.fillColor = IPRTestColor(IPRRed);
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:shape renderScale:1];
    auto measure = [&](int frames, void (^update)(int)) {
        for (int i = 0; i < frames; ++i) {
            update(i);
            XCTAssertNotNil([harness render]);
        }
    };
    measure(1, ^(int i) {});
    auto cold = [harness.renderer _pathCacheStatisticsForLayer:shape];
    measure(12, ^(int i) {
        shape.fillColor = IPRTestColor(i % 2 ? IPRRed : IPRGreen);
    });
    XCTAssertEqual([harness.renderer _pathCacheStatisticsForLayer:shape].materializations, cold.materializations);
    measure(12, ^(int i) {
        shape.bounds = CGRectMake((i + 1) * 0.25, 0, 128, 128);
    });
    XCTAssertEqual([harness.renderer _pathCacheStatisticsForLayer:shape].preparations, cold.preparations);
    XCTAssertEqual([harness.renderer _pathCacheStatisticsForLayer:shape].materializations, cold.materializations + 12);
    harness.renderer.renderScale = 2;
    [harness render];
    auto scales = [harness.renderer _pathCacheStatisticsForLayer:shape];
    measure(12, ^(int i) {
        harness.renderer.renderScale = i % 2 ? 2 : 1;
    });
    XCTAssertEqual([harness.renderer _pathCacheStatisticsForLayer:shape].preparations, scales.preparations);
    XCTAssertEqual([harness.renderer _pathCacheStatisticsForLayer:shape].materializations, scales.materializations);
    XCTAssertEqual([harness.renderer _pathCacheStatisticsForLayer:shape].uploads, scales.uploads);
}

@end
