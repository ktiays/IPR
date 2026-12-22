//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//


#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRBlurFilter.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#include "Metal/LayerRenderer.h"
#include "Metal/ShaderResources.h"
#include "Diagnostics/Diagnostics.h"
#include <string>
#include <vector>

/// The shared shader library, pipeline cache and samplers of a device.
@interface IPRShaderResourcesTests : XCTestCase
@end

@implementation IPRShaderResourcesTests

- (void)testPipelinesAreCachedByFunctionAndFormat {
    IPR_REQUIRE_METAL();
    ipr::metal::ShaderResources resources(MTLCreateSystemDefaultDevice());
    const size_t preparedCount = resources.fullScreenPipelineCount();
    // The color-matrix stage of the device's precision family is prepared with the resources.
    NSString *fragment = resources.usesHalfPrecisionShaders() ? ipr::metal::shaderFunction::colorMatrixHalfFragment
                                                              : ipr::metal::shaderFunction::colorMatrixFragment;
    id<MTLRenderPipelineState> first = resources.fullScreenPipeline(fragment, MTLPixelFormatRGBA16Unorm);
    XCTAssertNotNil(first);
    XCTAssertEqual(first, resources.fullScreenPipeline(fragment, MTLPixelFormatRGBA16Unorm));
    XCTAssertNotEqual(first, resources.fullScreenPipeline(fragment, MTLPixelFormatBGRA8Unorm));
    XCTAssertEqual(resources.fullScreenPipelineCount(), preparedCount, @"both intermediate formats of 8- and 16-bit destinations are prepared");
    // An extended-range destination's intermediate format is made on first use, once.
    id<MTLRenderPipelineState> extended = resources.fullScreenPipeline(fragment, MTLPixelFormatRGBA16Float);
    XCTAssertNotEqual(first, extended);
    XCTAssertEqual(extended, resources.fullScreenPipeline(fragment, MTLPixelFormatRGBA16Float));
    XCTAssertEqual(resources.fullScreenPipelineCount(), preparedCount + 1);
    XCTAssertNotNil(resources.sampler(false));
    XCTAssertNotNil(resources.sampler(true));
    XCTAssertNotEqual(resources.sampler(false), resources.sampler(true));
    XCTAssertNotNil(resources.fullScreenQuadBuffer());
    XCTAssertEqual(resources.computePipeline(ipr::metal::shaderFunction::pathFieldKernel), resources.computePipeline(ipr::metal::shaderFunction::pathFieldKernel));
}

- (void)testPathFieldThreadgroupMemoryFitsMinimumBudget {
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    ipr::metal::ShaderResources resources(device);
    id<MTLComputePipelineState> pipeline =
        resources.computePipeline(ipr::metal::shaderFunction::pathFieldKernel);
    XCTAssertNotNil(pipeline);
    XCTAssertLessThanOrEqual(pipeline.staticThreadgroupMemoryLength, (NSUInteger)(16 * 1024));
    XCTAssertLessThanOrEqual(pipeline.staticThreadgroupMemoryLength, device.maxThreadgroupMemoryLength);
}

- (void)testMissingFunctionIsReportedOnce {
    IPR_REQUIRE_METAL();
    std::vector<std::string> captured;
    ipr::ScopedDiagnosticSink sink([&](const ipr::Diagnostic &diagnostic) {
        if (diagnostic.level == ipr::DiagnosticLevel::Error) {
            captured.push_back(std::string(diagnostic.message));
        }
    });
    ipr::metal::ShaderResources resources(MTLCreateSystemDefaultDevice());
    XCTAssertNil(resources.fullScreenPipeline(@"noSuchFunction", MTLPixelFormatRGBA16Unorm));
    XCTAssertNil(resources.fullScreenPipeline(@"noSuchFunction", MTLPixelFormatRGBA16Unorm));
    XCTAssertNil(resources.computePipeline(@"noSuchFunction"));
    XCTAssertEqual(captured.size(), 1u);
}

// Every blur in a scene runs on the pipelines the renderer prepares with its shader resources.
- (void)testFiltersShareTheRendererPipelines {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    auto addBlurredLayer = [&](CGRect frame) {
        IPRLayer *layer = [IPRLayer new];
        layer.frame = frame;
        layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:frame.size color:IPRRed];
        IPRBlurFilter *blur = [IPRBlurFilter new];
        blur.radius = 2;
        layer.filters = @[ blur ];
        [root addSublayer:layer];
    };
    addBlurredLayer(CGRectMake(4, 4, 16, 16));
    addBlurredLayer(CGRectMake(32, 4, 16, 16));
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    const auto resources = [harness.renderer _cppRenderer].shaderResources();
    const size_t pipelines = resources->fullScreenPipelineCount();
    [harness render];
    XCTAssertEqual(resources->fullScreenPipelineCount(), pipelines);
    XCTAssertGreaterThan(pipelines, 0u);
    addBlurredLayer(CGRectMake(4, 32, 16, 16));
    [harness render];
    XCTAssertEqual(resources->fullScreenPipelineCount(), pipelines);
}

@end
