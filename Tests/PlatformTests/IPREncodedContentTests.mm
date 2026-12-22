//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Encoded contents on Metal: a registered encoder's output
// composites like any content, under a destination-in layer, a filter and a mesh transform; luminance-alpha
// and ten-bit contents read according to their image formats; a persistent texture the encoder
// owns is read; a new parameter block draws the next frame.

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/Contents/IPRLayerContentBridge.h"
#import "include/IPRLayerEncodedContent.h"
#include "Metal/Contents/ContentEncoder.h"
#include "Metal/LayerRenderer.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/EncodedContent.h"
#include "Scene/MeshTransform.h"
#include <array>
#include <cmath>
#include <map>
#include <vector>

namespace {

NSString *const kEncoderSource = @R"(
#include <metal_stdlib>
using namespace metal;
struct Varyings {
    float4 position [[position]];
};
vertex Varyings encodedContentVertex(uint vertexID [[vertex_id]]) {
    const float2 corner = float2((vertexID << 1) & 2, vertexID & 2);
    Varyings result;
    result.position = float4(corner * 2 - 1, 0, 1);
    return result;
}
fragment float4 encodedContentColor(Varyings in [[stage_in]], constant float4 &color [[buffer(0)]]) {
    return color;
}
fragment float4 encodedContentTexture(Varyings in [[stage_in]], texture2d<float> texture [[texture(0)]]) {
    return texture.read(uint2(0, 0));
}
)";

/// An output drawing into a CPU-readable BGRA8 texture of the frame's size.
class ReadableOutput : public ipr::metal::RenderOutput {
public:
    id<MTLTexture> texture = nil;
    size_t frames = 0;
    void render(ipr::metal::RenderContext &context, const std::function<void(id<MTLTexture>)> &draw) override {
        auto descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                             width:(NSUInteger)context.drawablePixelSize.width
                                                                            height:(NSUInteger)context.drawablePixelSize.height
                                                                         mipmapped:NO];
        descriptor.storageMode = MTLStorageModeShared;
        descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        texture = [context.device newTextureWithDescriptor:descriptor];
        draw(texture);
        ++frames;
    }
    /// Red, green, blue and alpha at (x, y), as stored.
    std::array<int, 4> pixel(NSUInteger x, NSUInteger y) const {
        uint8_t bgra[4] = {};
        [texture getBytes:bgra bytesPerRow:texture.width * 4 fromRegion:MTLRegionMake2D(x, y, 1, 1) mipmapLevel:0];
        return {bgra[2], bgra[1], bgra[0], bgra[3]};
    }
};

bool near(const std::array<int, 4> &pixel, const std::array<int, 4> &expected, int tolerance = 1) {
    for (size_t index = 0; index < 4; ++index) {
        if (std::abs(pixel[index] - expected[index]) > tolerance) {
            return false;
        }
    }
    return true;
}

NSString *describe(const std::array<int, 4> &pixel) {
    return [NSString stringWithFormat:@"(%d, %d, %d, %d)", pixel[0], pixel[1], pixel[2], pixel[3]];
}

/// The encoders these tests register on `device`: "color" fills the content with the parameter block's
/// four floats, "texture" with the texel of a 1 × 1 texture it owns, in every format the tests use.
void registerEncoders(id<MTLDevice> device) {
    NSError *error = nil;
    id<MTLLibrary> library = [device newLibraryWithSource:kEncoderSource options:nil error:&error];
    if (!library) {
        return;
    }
    auto pipelines = std::make_shared<std::map<std::pair<NSString *, MTLPixelFormat>, id<MTLRenderPipelineState>>>();
    for (NSString *fragment in @[@"encodedContentColor", @"encodedContentTexture"]) {
        for (const MTLPixelFormat format : {MTLPixelFormatBGRA8Unorm, MTLPixelFormatRG16Float, MTLPixelFormatRGB10A2Unorm}) {
            MTLRenderPipelineDescriptor *descriptor = [MTLRenderPipelineDescriptor new];
            descriptor.vertexFunction = [library newFunctionWithName:@"encodedContentVertex"];
            descriptor.fragmentFunction = [library newFunctionWithName:fragment];
            descriptor.colorAttachments[0].pixelFormat = format;
            (*pipelines)[{fragment, format}] = [device newRenderPipelineStateWithDescriptor:descriptor error:&error];
        }
    }
    ipr::metal::ContentEncoder color;
    color.encode = [pipelines](const ipr::metal::ContentEncoderArguments &arguments) {
        [arguments.encoder setRenderPipelineState:pipelines->at({@"encodedContentColor", arguments.pixelFormat})];
        float values[4] = {};
        std::memcpy(values, arguments.parameters->data(), std::min(sizeof(values), arguments.parameters->size()));
        [arguments.encoder setFragmentBytes:values length:sizeof(values) atIndex:0];
        [arguments.encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    };
    ipr::metal::registerContentEncoder(device, "color", std::move(color));

    MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                          width:1
                                                                                         height:1
                                                                                      mipmapped:NO];
    descriptor.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> texel = [device newTextureWithDescriptor:descriptor];
    const uint8_t green[4] = {0, 255, 0, 255};
    [texel replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:green bytesPerRow:4];
    ipr::metal::ContentEncoder texture;
    texture.textures = {texel};
    texture.encode = [pipelines, texel](const ipr::metal::ContentEncoderArguments &arguments) {
        [arguments.encoder setRenderPipelineState:pipelines->at({@"encodedContentTexture", arguments.pixelFormat})];
        [arguments.encoder setFragmentTexture:texel atIndex:0];
        [arguments.encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    };
    ipr::metal::registerContentEncoder(device, "texture", std::move(texture));
}

std::vector<uint8_t> colorBlock(float red, float green, float blue, float alpha) {
    const float values[4] = {red, green, blue, alpha};
    std::vector<uint8_t> bytes(sizeof(values));
    std::memcpy(bytes.data(), values, sizeof(values));
    return bytes;
}

std::shared_ptr<ipr::Layer> makeLayer(ipr::Rect frame) {
    auto layer = std::make_shared<ipr::Layer>();
    layer->setFrame(frame);
    return layer;
}

/// A layer at `frame` showing a content of `encoder`, filled with `color` by the "color" encoder.
std::pair<std::shared_ptr<ipr::Layer>, std::shared_ptr<ipr::EncodedContent>> encodedLayer(
    ipr::Rect frame,
    std::array<float, 4> color,
    const std::string &encoder = "color"
) {
    auto layer = makeLayer(frame);
    auto content = std::make_shared<ipr::EncodedContent>(encoder);
    content->setParameters(colorBlock(color[0], color[1], color[2], color[3]));
    layer->setContent(content);
    return {layer, content};
}

/// A 32 × 32 frame of `root`'s scene at scale 1.
struct Frame {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    ipr::metal::LayerRenderer renderer{device};
    std::shared_ptr<ReadableOutput> output = std::make_shared<ReadableOutput>();

    explicit Frame(const std::shared_ptr<ipr::Layer> &root) {
        registerEncoders(device);
        renderer.setWaitsForCompletion(true);
        renderer.setLayer(root);
        renderer.setOutput(output);
        renderer.renderIfNeeded();
    }
};

} // namespace

@interface IPREncodedContentTests : XCTestCase
@end

@implementation IPREncodedContentTests

- (void)testEncoderOutputCompositesLikeContents {
    IPR_REQUIRE_METAL();
    auto root = makeLayer({0, 0, 32, 32});
    auto [layer, content] = encodedLayer({8, 8, 16, 16}, {0.2f, 0.4f, 0.6f, 1});
    root->addSublayer(layer);
    auto [translucent, translucentContent] = encodedLayer({0, 24, 8, 8}, {1, 0, 0, 1});
    translucent->setOpacity(0.5);
    root->addSublayer(translucent);
    Frame frame(root);
    XCTAssertEqual(frame.output->frames, 1u);
    const auto inside = frame.output->pixel(16, 16);
    XCTAssertTrue(near(inside, {51, 102, 153, 255}), @"%@", describe(inside));
    const auto corner = frame.output->pixel(23, 23);
    XCTAssertTrue(near(corner, {51, 102, 153, 255}), @"%@", describe(corner));
    XCTAssertTrue(near(frame.output->pixel(2, 2), {0, 0, 0, 0}));
    XCTAssertTrue(near(frame.output->pixel(25, 16), {0, 0, 0, 0}));
    const auto half = frame.output->pixel(4, 28);
    XCTAssertTrue(near(half, {128, 0, 0, 128}), @"%@", describe(half));
}

- (void)testDestinationInLayerMasksEncodedContent {
    IPR_REQUIRE_METAL();
    auto root = makeLayer({0, 0, 32, 32});
    auto group = makeLayer({0, 0, 32, 32});
    group->setIsolatesCompositing(true);
    auto [layer, content] = encodedLayer({0, 0, 32, 32}, {1, 0, 0, 1});
    group->addSublayer(layer);
    auto mask = makeLayer({0, 0, 16, 32});
    mask->setBackgroundColor({1, 1, 1, 1});
    mask->setCompositingMode(ipr::CompositingMode::DestinationIn);
    group->addSublayer(mask);
    root->addSublayer(group);
    Frame frame(root);
    const auto kept = frame.output->pixel(8, 16);
    XCTAssertTrue(near(kept, {255, 0, 0, 255}), @"%@", describe(kept));
    const auto cleared = frame.output->pixel(24, 16);
    XCTAssertTrue(near(cleared, {0, 0, 0, 0}), @"%@", describe(cleared));
}

- (void)testFilterAppliesToEncodedContent {
    IPR_REQUIRE_METAL();
    auto root = makeLayer({0, 0, 32, 32});
    auto [layer, content] = encodedLayer({0, 0, 32, 32}, {1, 0, 0, 1});
    auto filter = std::make_shared<ipr::ColorMatrixFilter>();
    ipr::ColorMatrix swap;
    swap.m11 = 0;
    swap.m13 = 1;
    swap.m31 = 1;
    swap.m33 = 0;
    filter->setColorMatrix(swap);
    layer->setFilters({filter});
    root->addSublayer(layer);
    Frame frame(root);
    const auto swapped = frame.output->pixel(16, 16);
    XCTAssertTrue(near(swapped, {0, 0, 255, 255}), @"%@", describe(swapped));
}

- (void)testMeshTransformAppliesToEncodedContent {
    IPR_REQUIRE_METAL();
    auto root = makeLayer({0, 0, 32, 32});
    auto [layer, content] = encodedLayer({0, 0, 32, 32}, {0, 1, 0, 1});
    // One face drawing the whole content into the layer's left half.
    std::vector<ipr::MeshVertex> vertices = {
        {{0, 0}, {0, 0, 0}},
        {{1, 0}, {0.5f, 0, 0}},
        {{1, 1}, {0.5f, 1, 0}},
        {{0, 1}, {0, 1, 0}},
    };
    layer->setMeshTransform(ipr::MeshTransform::create(std::move(vertices), {ipr::MeshFace{{0, 1, 2, 3}, {0, 0, 0, 0}}}));
    root->addSublayer(layer);
    Frame frame(root);
    const auto drawn = frame.output->pixel(8, 16);
    XCTAssertTrue(near(drawn, {0, 255, 0, 255}), @"%@", describe(drawn));
    const auto beyond = frame.output->pixel(24, 16);
    XCTAssertTrue(near(beyond, {0, 0, 0, 0}), @"%@", describe(beyond));
}

- (void)testLuminanceAlphaContentReadsAsPremultipliedGray {
    IPR_REQUIRE_METAL();
    auto root = makeLayer({0, 0, 32, 32});
    // Red holds the (premultiplied) luminance and green the alpha (`LAh`).
    auto [layer, content] = encodedLayer({0, 0, 32, 32}, {0.25f, 0.5f, 0, 0});
    content->setPixelFormat(ipr::PixelFormat::RG16Float);
    root->addSublayer(layer);
    Frame frame(root);
    const auto gray = frame.output->pixel(16, 16);
    XCTAssertTrue(near(gray, {64, 64, 64, 128}), @"%@", describe(gray));
}

- (void)testTenBitContentIsOpaque {
    IPR_REQUIRE_METAL();
    auto root = makeLayer({0, 0, 32, 32});
    auto [layer, content] = encodedLayer({0, 0, 32, 32}, {1, 0, 0, 0});
    content->setPixelFormat(ipr::PixelFormat::RGB10A2Unorm);
    root->addSublayer(layer);
    auto [opaque, opaqueContent] = encodedLayer({0, 0, 8, 8}, {0, 0.5f, 0, 0.5f});
    opaqueContent->setAlpha(ipr::EncodedContentAlpha::Opaque);
    root->addSublayer(opaque);
    Frame frame(root);
    const auto red = frame.output->pixel(16, 16);
    XCTAssertTrue(near(red, {255, 0, 0, 255}), @"%@", describe(red));
    const auto green = frame.output->pixel(4, 4);
    XCTAssertTrue(near(green, {0, 128, 0, 255}), @"%@", describe(green));
}

- (void)testExplicitPixelSizeIsStretchedOverTheBounds {
    IPR_REQUIRE_METAL();
    auto root = makeLayer({0, 0, 32, 32});
    // A 4 × 4 surface stretched over 32 × 32 points.
    auto [layer, content] = encodedLayer({0, 0, 32, 32}, {0, 0, 1, 1});
    content->setPixelSize(ipr::Size{4, 4});
    root->addSublayer(layer);
    Frame frame(root);
    XCTAssertTrue(near(frame.output->pixel(0, 0), {0, 0, 255, 255}));
    XCTAssertTrue(near(frame.output->pixel(31, 31), {0, 0, 255, 255}));
}

- (void)testEncoderReadsTexturesItOwns {
    IPR_REQUIRE_METAL();
    auto root = makeLayer({0, 0, 32, 32});
    auto [layer, content] = encodedLayer({0, 0, 32, 32}, {0, 0, 0, 0}, "texture");
    root->addSublayer(layer);
    Frame frame(root);
    const auto green = frame.output->pixel(16, 16);
    XCTAssertTrue(near(green, {0, 255, 0, 255}), @"%@", describe(green));
}

/// The task declares what it writes and the textures the encoder reads, and its schedule covers every
/// access: a backend that derives barriers from the declarations misses none.
- (void)testTaskDeclaresItsAccesses {
    IPR_REQUIRE_METAL();
    auto root = makeLayer({0, 0, 32, 32});
    auto [layer, content] = encodedLayer({0, 0, 32, 32}, {0, 0, 0, 0}, "texture");
    root->addSublayer(layer);
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    registerEncoders(device);
    ipr::metal::LayerRenderer renderer(device);
    renderer.setAuditsTaskDeclarations(true);
    renderer.setWaitsForCompletion(true);
    auto output = std::make_shared<ReadableOutput>();
    renderer.setLayer(root);
    renderer.setOutput(output);
    renderer.renderIfNeeded();
    XCTAssertGreaterThan(renderer.auditedTaskCount(), 0u);
    XCTAssertEqual(renderer.undeclaredTaskAccessCount(), 0u);
    XCTAssertEqual(renderer.taskRecorder().invalidDrawStepCount(), 0u);
    XCTAssertEqual(renderer.taskRecorder().uncoveredAccessCount(), 0u);
    // The content's task, the frame's pass and the frame's copy into the drawable: nothing else.
    XCTAssertEqual(renderer.taskRecorder().lastSchedule().passes, 3u);
    XCTAssertTrue(near(output->pixel(16, 16), {0, 255, 0, 255}));
}

- (void)testNewParameterBlockDrawsTheNextFrame {
    IPR_REQUIRE_METAL();
    auto root = makeLayer({0, 0, 32, 32});
    auto [layer, content] = encodedLayer({0, 0, 32, 32}, {1, 0, 0, 1});
    root->addSublayer(layer);
    Frame frame(root);
    XCTAssertTrue(near(frame.output->pixel(16, 16), {255, 0, 0, 255}));
    XCTAssertFalse(frame.renderer.needsRedraw());
    content->setParameters(colorBlock(0, 0, 1, 1));
    XCTAssertTrue(frame.renderer.needsRedraw());
    frame.renderer.renderIfNeeded();
    XCTAssertEqual(frame.output->frames, 2u);
    const auto blue = frame.output->pixel(16, 16);
    XCTAssertTrue(near(blue, {0, 0, 255, 255}), @"%@", describe(blue));
}

/// The Objective-C wrapper holds the Core content, and an encoder registered through it draws it.
- (void)testObjectiveCWrapperDrawsThroughItsEncoder {
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    NSError *error = nil;
    id<MTLLibrary> library = [device newLibraryWithSource:kEncoderSource options:nil error:&error];
    MTLRenderPipelineDescriptor *descriptor = [MTLRenderPipelineDescriptor new];
    descriptor.vertexFunction = [library newFunctionWithName:@"encodedContentVertex"];
    descriptor.fragmentFunction = [library newFunctionWithName:@"encodedContentColor"];
    descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:descriptor error:&error];
    XCTAssertNotNil(pipeline);
    [IPRLayerEncodedContent registerEncoderWithIdentifier:@"wrapped"
                                                   device:device
                                                 textures:@[]
                                                  handler:^(id<MTLRenderCommandEncoder> encoder, NSUInteger, NSUInteger, MTLPixelFormat,
                                                      NSData *parameters) {
        [encoder setRenderPipelineState:pipeline];
        [encoder setFragmentBytes:parameters.bytes length:parameters.length atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    }];
    IPRLayerEncodedContent *wrapper = [[IPRLayerEncodedContent alloc] initWithEncoder:@"wrapped"];
    const auto block = colorBlock(1, 1, 0, 1);
    wrapper.parameters = [NSData dataWithBytes:block.data() length:block.size()];
    XCTAssertEqual(wrapper.pixelFormat, MTLPixelFormatBGRA8Unorm);
    wrapper.pixelFormat = MTLPixelFormatRG16Float;
    XCTAssertEqual(wrapper.pixelFormat, MTLPixelFormatRG16Float);
    wrapper.pixelFormat = MTLPixelFormatBGRA8Unorm;
    auto content = ipr::bridge::content(wrapper);
    XCTAssertTrue(std::dynamic_pointer_cast<ipr::EncodedContent>(content) != nullptr);
    XCTAssertEqual(ipr::bridge::contentBridge(content), wrapper);
    auto root = makeLayer({0, 0, 32, 32});
    auto layer = makeLayer({0, 0, 32, 32});
    layer->setContent(content);
    root->addSublayer(layer);
    Frame frame(root);
    const auto yellow = frame.output->pixel(16, 16);
    XCTAssertTrue(near(yellow, {255, 255, 0, 255}), @"%@", describe(yellow));
    [IPRLayerEncodedContent unregisterEncoderWithIdentifier:@"wrapped" device:device];
}

- (void)testContentWithoutAnEncoderIsNotDrawn {
    IPR_REQUIRE_METAL();
    auto root = makeLayer({0, 0, 32, 32});
    auto [layer, content] = encodedLayer({0, 0, 32, 32}, {1, 0, 0, 1}, "unregistered");
    root->addSublayer(layer);
    Frame frame(root);
    XCTAssertEqual(frame.output->frames, 1u);
    XCTAssertFalse(near(frame.output->pixel(16, 16), {255, 0, 0, 255}));
}

@end
