//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

//
//  GPU path field gates: the coverage evaluator against exact pixel areas (Clipper2 at a fine grid
//  as an independent area oracle, plus closed-form cases).
//

#import <XCTest/XCTest.h>

#import "PlatformTests/IPRTestSupport.h"
#include "Metal/Shapes/PathFieldKernel.h"
#include "Path/PathGeometry.h"
#include "Support/PolygonReference.h"

using namespace ipr::path;
using namespace iprtest;

@interface IPRPathFieldTests : XCTestCase
@end

@implementation IPRPathFieldTests

// MARK: - Harness

struct FieldRun {
    id<MTLTexture> texture;
    IPRTextureReadback *readback;
};

static FieldRun IPRRunKernel(XCTestCase *self, id<MTLDevice> device, const std::vector<ipr::shader::PathSegment> &segments,
                             ipr::shader::PathFieldParams params, MTLPixelFormat format) {
    FieldRun run;
    std::unique_ptr<ipr::metal::PathFieldKernel> kernel = std::make_unique<ipr::metal::PathFieldKernel>(std::make_shared<ipr::metal::ShaderResources>(device));
    XCTAssertNotNil(kernel->pipelineState());
    const NSUInteger bytes = std::max<size_t>(segments.size(), 1) * sizeof(ipr::shader::PathSegment);
    id<MTLBuffer> buffer = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
    if (!segments.empty()) {
        memcpy(buffer.contents, segments.data(), segments.size() * sizeof(ipr::shader::PathSegment));
    }
    MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:params.width height:params.height mipmapped:NO];
    desc.usage = MTLTextureUsageShaderWrite | MTLTextureUsageShaderRead;
    desc.storageMode = MTLStorageModeShared;
    run.texture = [device newTextureWithDescriptor:desc];
    id<MTLCommandQueue> queue = [device newCommandQueue];
    id<MTLCommandBuffer> cb = [queue commandBuffer];
    params.segmentCount = (uint32_t)segments.size();
    XCTAssertTrue(kernel->encode(buffer, params, run.texture, cb));
    [cb commit];
    [cb waitUntilCompleted];
    XCTAssertEqual(cb.status, MTLCommandBufferStatusCompleted);
    NSLog(@"path field kernel: %u x %u, %zu segments, mode %u, GPU %.2f ms", params.width, params.height, segments.size(), params.mode, (cb.GPUEndTime - cb.GPUStartTime) * 1000.0);
    run.readback = [[IPRTextureReadback alloc] initWithTexture:run.texture device:device];
    return run;
}

/// Segments in double for the reference.
struct DSeg {
    double ax, ay, bx, by;
    uint32_t set;
};

static std::vector<DSeg> IPRDoubles(const std::vector<ipr::shader::PathSegment> &segments) {
    std::vector<DSeg> out;
    for (const ipr::shader::PathSegment &s : segments) {
        out.push_back({ s.a.x, s.a.y, s.b.x, s.b.y, s.set });
    }
    return out;
}

/// Exact area of a set inside a pixel: Clipper2 at a fine grid (scale 2^20) on the double segments.
static Paths64 IPRSetPolygons(const std::vector<DSeg> &segs, uint32_t set, double scale) {
    // Segments come from closed polygons in order; rebuild paths by following consecutive edges.
    Paths64 paths;
    Path64 current;
    for (size_t i = 0; i < segs.size(); ++i) {
        if (segs[i].set != set) { continue; }
        current.push_back(Point64((int64_t)std::llround(segs[i].ax * scale), (int64_t)std::llround(segs[i].ay * scale)));
        const bool closes = i + 1 >= segs.size() || segs[i + 1].set != set ||
            !(segs[i + 1].ax == segs[i].bx && segs[i + 1].ay == segs[i].by);
        if (closes) {
            paths.push_back(current);
            current.clear();
        }
    }
    return paths;
}

static double IPRRefPixelArea(const Paths64 &setPolys, double x0, double y0, double scale) {
    Path64 pixel = { Point64((int64_t)std::llround(x0 * scale), (int64_t)std::llround(y0 * scale)),
                     Point64((int64_t)std::llround((x0 + 1) * scale), (int64_t)std::llround(y0 * scale)),
                     Point64((int64_t)std::llround((x0 + 1) * scale), (int64_t)std::llround((y0 + 1) * scale)),
                     Point64((int64_t)std::llround(x0 * scale), (int64_t)std::llround((y0 + 1) * scale)) };
    Paths64 inter = Clipper2Lib::Intersect(setPolys, { pixel }, Clipper2Lib::FillRule::NonZero);
    return Clipper2Lib::Area(inter) / (scale * scale);
}

static double IPRRefPixelIntersection(const Paths64 &a, const Paths64 &b, double x0, double y0, double scale) {
    Paths64 both = Clipper2Lib::Intersect(a, b, Clipper2Lib::FillRule::NonZero);
    return IPRRefPixelArea(both, x0, y0, scale);
}

static std::vector<ipr::shader::PathSegment> IPRSegmentsOfPolygons(const std::vector<std::vector<Vec2>> &polys, uint32_t set) {
    std::vector<ipr::shader::PathSegment> out;
    for (const auto &poly : polys) {
        for (size_t i = 0; i < poly.size(); ++i) {
            const Vec2 a = poly[i], b = poly[(i + 1) % poly.size()];
            ipr::shader::PathSegment s;
            s.a = simd_make_float2((float)a.x, (float)a.y);
            s.b = simd_make_float2((float)b.x, (float)b.y);
            s.set = set;
            s.padding = 0;
            out.push_back(s);
        }
    }
    return out;
}

// MARK: - Coverage

- (void)_checkCoverageForFill:(const std::vector<std::vector<Vec2>> &)fill stroke:(const std::vector<std::vector<Vec2>> &)stroke
                        width:(uint32_t)width height:(uint32_t)height name:(const char *)name {
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    std::vector<ipr::shader::PathSegment> segments = IPRSegmentsOfPolygons(fill, ipr::shader::PathFieldSetFill);
    std::vector<ipr::shader::PathSegment> strokeSegs = IPRSegmentsOfPolygons(stroke, ipr::shader::PathFieldSetStroke);
    segments.insert(segments.end(), strokeSegs.begin(), strokeSegs.end());
    const std::vector<DSeg> segs = IPRDoubles(segments);
    const double scale = 1048576.0;
    const Paths64 fillPolys = IPRSetPolygons(segs, ipr::shader::PathFieldSetFill, scale);
    const Paths64 strokePolys = IPRSetPolygons(segs, ipr::shader::PathFieldSetStroke, scale);

    // Run 1: opaque red fill, opaque green stroke: R = a(F \\ S), G = a(S).
    ipr::shader::PathFieldParams params = {};
    params.width = width;
    params.height = height;
    params.mode = ipr::shader::PathFieldModeCoverage;
    params.fillColor = simd_make_float4(1, 0, 0, 1);
    params.strokeColor = simd_make_float4(0, 1, 0, 1);
    FieldRun opaque = IPRRunKernel(self, device, segments, params, MTLPixelFormatRGBA32Float);
    // Run 2: translucent stroke (alpha 0.5): G = 0.5·a(S), R = a(F) − 0.5·a(F ∩ S).
    params.strokeColor = simd_make_float4(0, 0.5, 0, 0.5);
    FieldRun translucent = IPRRunKernel(self, device, segments, params, MTLPixelFormatRGBA32Float);

    double worstFill = 0, worstStroke = 0, worstBoth = 0;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const double aF = IPRRefPixelArea(fillPolys, x, y, scale);
            const double aS = IPRRefPixelArea(strokePolys, x, y, scale);
            const double aFS = IPRRefPixelIntersection(fillPolys, strokePolys, x, y, scale);
            const simd_float4 o = [opaque.readback pixelAtX:x y:y];
            const simd_float4 t = [translucent.readback pixelAtX:x y:y];
            worstStroke = std::max(worstStroke, std::fabs(o.y - aS));
            worstFill = std::max(worstFill, std::fabs(o.x - (aF - aFS)));
            // Recover a(F ∩ S) from the translucent run: R = aF − 0.5·aFS.
            const double both = (aF - t.x) / 0.5;
            worstBoth = std::max(worstBoth, std::fabs(both - aFS));
            XCTAssertLessThanOrEqual(o.x + o.y, 1.0 + 1e-5, @"%s (%u,%u) alpha sum", name, x, y);
        }
    }
    NSLog(@"path field coverage %s: max |Δ a(F\\S)| %.2e, |Δ a(S)| %.2e, |Δ a(F∩S)| %.2e", name, worstFill, worstStroke, worstBoth);
    XCTAssertLessThan(worstFill, 1e-5);
    XCTAssertLessThan(worstStroke, 1e-5);
    XCTAssertLessThan(worstBoth, 2e-5);
}

- (void)testCoverageOfTriangleAndStrip {
    // Fill: a triangle. Stroke: a slanted strip crossing it. Pixels inside both, only one, edges
    // through corners, and a vertex exactly at a pixel centre.
    std::vector<std::vector<Vec2>> fill = { { { 1.5, 1.5 }, { 14.5, 2.5 }, { 6.5, 13.5 } } };
    std::vector<std::vector<Vec2>> stroke = { { { 0.3, 6.2 }, { 15.7, 3.1 }, { 15.9, 5.4 }, { 0.5, 8.5 } } };
    [self _checkCoverageForFill:fill stroke:stroke width:16 height:16 name:"triangle and strip"];
}

- (void)testCoverageNamedPixels {
    // A pixel entirely inside both, identical sets, a shared edge, and a partially coincident edge.
    std::vector<std::vector<Vec2>> fill = { { { 0, 0 }, { 6, 0 }, { 6, 6 }, { 0, 6 } } };
    std::vector<std::vector<Vec2>> stroke = { { { 0, 0 }, { 6, 0 }, { 6, 6 }, { 0, 6 } } };
    [self _checkCoverageForFill:fill stroke:stroke width:8 height:8 name:"identical sets"];
    std::vector<std::vector<Vec2>> stroke2 = { { { 3, 0 }, { 9, 0 }, { 9, 6 }, { 3, 6 } } };
    [self _checkCoverageForFill:fill stroke:stroke2 width:10 height:8 name:"shared boundary x = 6 partly"];
    std::vector<std::vector<Vec2>> stroke3 = { { { 6, 1.5 }, { 9, 1.5 }, { 9, 4.5 }, { 6, 4.5 } } };
    [self _checkCoverageForFill:fill stroke:stroke3 width:10 height:8 name:"partially coincident edge"];
    // The [0, 0.7] fill / [0.6, 0.8] stroke pixel: intersection 0.1, fill-only 0.6, stroke 0.2.
    std::vector<std::vector<Vec2>> fill4 = { { { 0, 0 }, { 0.7, 0 }, { 0.7, 1 }, { 0, 1 } } };
    std::vector<std::vector<Vec2>> stroke4 = { { { 0.6, 0 }, { 0.8, 0 }, { 0.8, 1 }, { 0.6, 1 } } };
    [self _checkCoverageForFill:fill4 stroke:stroke4 width:1 height:1 name:"0.7 / 0.6-0.8 pixel"];
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    std::vector<ipr::shader::PathSegment> segments = IPRSegmentsOfPolygons(fill4, ipr::shader::PathFieldSetFill);
    std::vector<ipr::shader::PathSegment> s4 = IPRSegmentsOfPolygons(stroke4, ipr::shader::PathFieldSetStroke);
    segments.insert(segments.end(), s4.begin(), s4.end());
    ipr::shader::PathFieldParams params = {};
    params.width = 1; params.height = 1; params.mode = ipr::shader::PathFieldModeCoverage;
    params.fillColor = simd_make_float4(1, 0, 0, 1);
    params.strokeColor = simd_make_float4(0, 1, 0, 1);
    FieldRun run = IPRRunKernel(self, device, segments, params, MTLPixelFormatRGBA32Float);
    simd_float4 px = [run.readback pixelAtX:0 y:0];
    XCTAssertEqualWithAccuracy(px.x, 0.6, 1e-6);
    XCTAssertEqualWithAccuracy(px.y, 0.2, 1e-6);
    XCTAssertEqualWithAccuracy(px.w, 0.8, 1e-6);  // combined coverage 0.8, not 0.76
}

- (void)testCoverageWithManyBoundariesInOnePixel {
    // Ten near-vertical stroke strips and a fill covering the pixel's left 0.55.
    std::vector<std::vector<Vec2>> fill = { { { 0, 0 }, { 0.55, 0 }, { 0.55, 3 }, { 0, 3 } } };
    std::vector<std::vector<Vec2>> stroke;
    for (int i = 0; i < 10; ++i) {
        const double x = 0.05 + i * 0.1;
        stroke.push_back({ { x, 0 }, { x + 0.03, 0 }, { x + 0.04, 3 }, { x + 0.01, 3 } });
    }
    [self _checkCoverageForFill:fill stroke:stroke width:2 height:3 name:"ten boundaries"];
}

- (void)testThinStripCoverageIsExactAndTranslationInvariant {
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    double previousSum = -1.0;
    for (double offset : { 0.0, 0.13, 0.5, 0.91 }) {
        const double y0 = 3.0 + offset;
        std::vector<std::vector<Vec2>> strip = { { { 0.5, y0 }, { 7.5, y0 }, { 7.5, y0 + 0.1 }, { 0.5, y0 + 0.1 } } };
        std::vector<ipr::shader::PathSegment> segments = IPRSegmentsOfPolygons(strip, ipr::shader::PathFieldSetFill);
        ipr::shader::PathFieldParams params = {};
        params.width = 8; params.height = 8; params.mode = ipr::shader::PathFieldModeCoverage;
        params.fillColor = simd_make_float4(1, 0, 0, 1);
        params.strokeColor = simd_make_float4(0, 0, 0, 0);
        FieldRun run = IPRRunKernel(self, device, segments, params, MTLPixelFormatRGBA32Float);
        double sum = 0.0;
        for (uint32_t y = 0; y < 8; ++y) {
            for (uint32_t x = 0; x < 8; ++x) {
                const double v = [run.readback pixelAtX:x y:y].x;
                sum += v;
                // Closed form: the strip's overlap with the pixel row times its x overlap.
                const double yOverlap = std::max(0.0, std::min(y0 + 0.1, y + 1.0) - std::max(y0, (double)y));
                const double xOverlap = std::max(0.0, std::min(7.5, x + 1.0) - std::max(0.5, (double)x));
                XCTAssertEqualWithAccuracy(v, yOverlap * xOverlap, 1e-6, @"offset %.2f pixel (%u,%u)", offset, x, y);
            }
        }
        XCTAssertEqualWithAccuracy(sum, 0.7, 1e-5);
        if (previousSum >= 0) {
            XCTAssertEqualWithAccuracy(sum, previousSum, 1e-5);
        }
        previousSum = sum;
    }
}

@end
