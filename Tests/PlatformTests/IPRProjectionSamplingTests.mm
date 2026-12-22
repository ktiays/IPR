//
//  Created by ktiays on 2026/9/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"

/// A color projection samples its source through a mip chain only when the mapping can minify:
/// an affine mapping that magnifies or preserves scale on both axes reads the source directly
/// (no blit, no mip texture); perspective and minification on either axis keep the chain. Standalone images are stored as mip chains and never enter this path.
/// An axis-aligned scale is projected only for a trilinearly minified layer; with the linear
/// filter it draws directly under its context mapping.

@interface IPRProjectionSamplingTests : XCTestCase
@end

@implementation IPRProjectionSamplingTests

/// Renders a four-color raster (a content that is not stored as a mip chain, unlike a standalone
/// image) with a black child in a 64 x 48 pt frame under `transform` at scale 2 and returns the
/// frame's blit count, less the frame's copy into the drawable (a mip chain costs one blit). For an affine transform it also checks the
/// color at each quadrant's center and the child's through the transform. The projected layer
/// samples with `filter` as its minification filter.
- (uint64_t)_renderWithTransform:(CATransform3D)transform name:(const char *)name filter:(IPRLayerContentFilter)filter {
    const bool affine = transform.m14 == 0 && transform.m24 == 0 && transform.m44 == 1;
    const bool rectilinear = affine && transform.m12 == 0 && transform.m21 == 0 && transform.m11 > 0 && transform.m22 > 0;
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 160, 120);
    root.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(160, 120) color:IPRWhite];
    IPRLayer *projected = [IPRLayer new];
    projected.frame = CGRectMake(48, 36, 64, 48);
    const simd_float4 green = simd_make_float4(0, 1, 0, 1), yellow = simd_make_float4(1, 1, 0, 1);
    projected.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(128, 96)
        topLeft:IPRRed topRight:IPRBlue bottomLeft:green bottomRight:yellow];
    IPRLayer *child = [IPRLayer new];
    child.frame = CGRectMake(20, 14, 24, 20);
    child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(24, 20) color:simd_make_float4(0, 0, 0, 1)];
    [projected addSublayer:child];
    projected.transform = transform;
    projected.minificationFilter = filter;
    [root addSublayer:projected];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:2];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness.renderer _setRasterCacheEnabled:NO];
    [harness render];
    [harness render];
    const auto metrics = [harness.renderer _lastFrameMetrics];
    if (rectilinear && filter != IPRLayerContentFilterTrilinear) {
        XCTAssertEqual(metrics.projectionPasses, 0u, @"%s draws directly under its scale", name);
    } else {
        XCTAssertGreaterThan(metrics.projectionPasses, 0u, @"%s", name);
    }
    // Every frame ends with one blit, its copy from the retained frame target into the drawable; the rest
    // build the projection's mip chain.
    if (!affine) {
        return metrics.blitEncoders - 1;
    }
    struct Sample { CGPoint local; simd_float4 color; };
    const Sample samples[] = {
        {{16, 12}, IPRRed}, {{48, 12}, IPRBlue}, {{16, 38}, green}, {{48, 38}, yellow},
        {{32, 24}, simd_make_float4(0, 0, 0, 1)},
    };
    for (const auto &sample : samples) {
        // The transform acts about the layer's center (80, 60), in row-vector convention.
        const double x = sample.local.x - 32, y = sample.local.y - 24;
        const double rootX = 80 + x * transform.m11 + y * transform.m21;
        const double rootY = 60 + x * transform.m12 + y * transform.m22;
        IPRAssertPixel(harness.output, (NSUInteger)(rootX * 2), (NSUInteger)(rootY * 2), sample.color, .02);
    }
    return metrics.blitEncoders - 1;
}

- (void)testNonMinifyingAffineProjectionsSampleDirectly {
    IPR_REQUIRE_METAL();
    struct Case { const char *name; CATransform3D transform; };
    const Case cases[] = {
        {"rotation at unit scale", CATransform3DMakeRotation(0.3, 0, 0, 1)},
        {"magnification", CATransform3DMakeScale(1.5, 1.5, 1)},
        {"rotated magnification", CATransform3DConcat(CATransform3DMakeRotation(0.7, 0, 0, 1), CATransform3DMakeScale(1.25, 1.1, 1))},
        {"unit scale on one axis", CATransform3DMakeScale(1, 1.3, 1)},
    };
    for (const auto &c : cases) {
        XCTAssertEqual([self _renderWithTransform:c.transform name:c.name filter:IPRLayerContentFilterTrilinear], 0u,
            @"%s reads the source directly", c.name);
    }
}

- (void)testMinifyingAndPerspectiveProjectionsKeepTheChain {
    IPR_REQUIRE_METAL();
    // The rotation is applied before the perspective, so it acts on the layer's plane (m14).
    CATransform3D perspective = CATransform3DIdentity;
    perspective.m34 = -1.0 / 200;
    perspective = CATransform3DRotate(perspective, 0.4, 0, 1, 0);
    struct Case { const char *name; CATransform3D transform; };
    const Case cases[] = {
        {"uniform minification", CATransform3DMakeScale(0.5, 0.5, 1)},
        {"minification on one axis", CATransform3DMakeScale(1.5, 0.7, 1)},
        {"rotated minification", CATransform3DConcat(CATransform3DMakeRotation(0.5, 0, 0, 1), CATransform3DMakeScale(0.9, 0.9, 1))},
        {"perspective", perspective},
    };
    for (const auto &c : cases) {
        XCTAssertGreaterThan([self _renderWithTransform:c.transform name:c.name filter:IPRLayerContentFilterTrilinear], 0u,
            @"%s keeps the mip chain", c.name);
        // With the default linear filter a projected raster is sampled directly without mipmaps.
        XCTAssertEqual([self _renderWithTransform:c.transform name:c.name filter:IPRLayerContentFilterLinear], 0u,
            @"%s samples the raster directly by default", c.name);
    }
}

@end
