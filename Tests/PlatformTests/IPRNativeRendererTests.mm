//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/Filters/IPRFilterBridge.h"
#import "Bridge/Contents/IPRLayerContentBridge.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "Bridge/IPRRenderContext+Private.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRLayerImageContent.h"
#include "Metal/LayerRenderer.h"
#include "Metal/PixelFormat.h"
#include "Scene/BlurFilter.h"
#include "Scene/ShapeLayer.h"
#include "Scene/SDFLayer.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/ImageContent.h"
#include <cmath>
#include <cstring>

namespace {
class NativeImageSource : public ipr::ImageSource {
public:
    mutable size_t rasterizations = 0;
    ipr::Size pixelSize() const override { return {16, 16}; }
    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &pixels) const override {
        ++rasterizations;
        pixels.assign(width * height * 4, 0);
        for (size_t index = 0; index < pixels.size(); index += 4) {
            pixels[index + 2] = 255;
            pixels[index + 3] = 255;
        }
        return true;
    }
};
/// A native client's filter: the model carries the parameters, its pass is registered once.
class ReplacingFilter : public ipr::Filter {
public:
    std::weak_ptr<ipr::Layer> owner;
    size_t applications = 0;
};
class ReplacingFilterPass : public ipr::metal::FilterPass {
public:
    explicit ReplacingFilterPass(ReplacingFilter &filter) : filter_(filter) {}
    std::optional<ipr::metal::FilterOutput> apply(const ipr::metal::FilterInputs &inputs, ipr::metal::RenderContext &) override {
        ++filter_.applications;
        if (auto layer = filter_.owner.lock()) {
            layer->setFilters({});
        }
        if (!inputs.result) {
            return std::nullopt;
        }
        return ipr::metal::FilterOutput{inputs.result->surface, inputs.result->encoding};
    }
private:
    ReplacingFilter &filter_;
};
std::unique_ptr<ipr::metal::FilterPass> createReplacingFilterPass(const ipr::Filter &filter) {
    return std::make_unique<ReplacingFilterPass>(const_cast<ReplacingFilter &>(static_cast<const ReplacingFilter &>(filter)));
}
void registerReplacingFilterPass() {
    static const bool registered = [] {
        ipr::metal::registerFilterPassFactory({ipr::metal::matchesFilter<ReplacingFilter>, createReplacingFilterPass});
        return true;
    }();
    (void)registered;
}
// An output drawing into a texture it holds, optionally one it acquires from the pass context.
class TextureOutput : public ipr::metal::RenderOutput {
public:
    id<MTLTexture> target = nil;
    std::function<void()> beforeDraw;
    bool allocateFromContext = false;
    size_t frames = 0;
    void render(ipr::metal::RenderContext &context, const std::function<void(id<MTLTexture>)> &draw) override {
        if (allocateFromContext) {
            target = context.acquireTemporaryTexture((size_t)context.drawablePixelSize.width, (size_t)context.drawablePixelSize.height,
                {ipr::PixelFormat::BGRA8Unorm, ipr::TextureUsage::ShaderRead | ipr::TextureUsage::RenderTarget}, {.cpuWritable = true});
        }
        if (beforeDraw) {
            beforeDraw();
        }
        draw(target);
        ++frames;
    }
};

class NativeOutput : public ipr::metal::RenderOutput {
public:
    size_t frames = 0;
    id<MTLTexture> texture = nil;
    MTLPixelFormat pixelFormat = MTLPixelFormatBGRA8Unorm;
    void render(ipr::metal::RenderContext &context, const std::function<void(id<MTLTexture>)> &draw) override {
        auto descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixelFormat width:(NSUInteger)context.drawablePixelSize.width height:(NSUInteger)context.drawablePixelSize.height mipmapped:NO];
        descriptor.storageMode = MTLStorageModeShared;
        descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        texture = [context.device newTextureWithDescriptor:descriptor];
        draw(texture);
        ++frames;
    }
    std::vector<uint8_t> pixels() const {
        std::vector<uint8_t> result(texture.width * texture.height * 4);
        [texture getBytes:result.data() bytesPerRow:texture.width * 4 fromRegion:MTLRegionMake2D(0, 0, texture.width, texture.height) mipmapLevel:0];
        return result;
    }
};
}

@interface IPRContextUpdatingFilter : NSObject <IPRFilter>
@end
@implementation IPRContextUpdatingFilter
- (IPRFilterOutput *)applyWithInputs:(IPRFilterInputs *)inputs context:(IPRRenderContext *)context {
    [context _cppRenderContext].opacity = 0.25;
    return nil;
}
@end

@interface IPRContextUpdatingContent : NSObject <IPRLayerContent>
@end
@implementation IPRContextUpdatingContent
- (CGSize)contentSizeForRenderScale:(CGFloat)scale {
    return CGSizeMake(1, 1);
}
- (BOOL)renderContentToTexture:(id<MTLTexture>)texture atlasRect:(CGRect)rect inContext:(IPRRenderContext *)context {
    [context _cppRenderContext].opacity = 0.5;
    return NO;
}
- (id<MTLTexture>)standaloneTextureForTargetPixelSize:(CGSize)size inContext:(IPRRenderContext *)context {
    [context _cppRenderContext].opacity = 0.75;
    return nil;
}
@end

@interface IPRNativeRendererTests : XCTestCase
@end
@implementation IPRNativeRendererTests
- (void)testExternalCallbacksPreserveContextMutations {
    ipr::metal::RenderContext context;
    auto filter = ipr::bridge::filter([IPRContextUpdatingFilter new]);
    ipr::metal::FilterInputs inputs;
    auto pass = ipr::metal::filterPassForFilter(*filter);
    XCTAssertTrue(pass != nullptr);
    if (pass) {
        pass->apply(inputs, context);
    }
    XCTAssertEqual(context.opacity, 0.25);
    // A rasterizer references its model; the caller keeps the model alive.
    auto model = ipr::bridge::content([IPRContextUpdatingContent new]);
    auto content = ipr::metal::rasterizerForContent(model);
    content->render(nil, CGRectZero, context);
    XCTAssertEqual(context.opacity, 0.5);
    content->standaloneTexture(CGSizeMake(1, 1), context);
    XCTAssertEqual(context.opacity, 0.75);
}

- (void)testExternalCallbacksInvalidateWithoutLayerBridge {
    IPR_REQUIRE_METAL();
    auto layer = std::make_shared<ipr::Layer>();
    layer->setBounds({0, 0, 16, 16});
    IPRSolidColorContent *content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 16) color:simd_make_float4(1, 0, 0, 1)];
    IPRIdentityFilter *filter = [IPRIdentityFilter new];
    layer->setContent(ipr::bridge::content(content));
    layer->setFilters({ipr::bridge::filter(filter)});
    ipr::metal::LayerRenderer renderer(MTLCreateSystemDefaultDevice());
    renderer.setWaitsForCompletion(true);
    auto output = std::make_shared<NativeOutput>();
    renderer.setLayer(layer);
    renderer.setOutput(output);
    renderer.renderIfNeeded();
    [[NSNotificationCenter defaultCenter] postNotificationName:IPRFilterDidChangeNotification object:filter];
    renderer.renderIfNeeded();
    XCTAssertEqual(output->frames, 2u);
    content.color = simd_make_float4(0, 1, 0, 1);
    [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:content];
    renderer.renderIfNeeded();
    XCTAssertEqual(output->frames, 3u);
    XCTAssertTrue(output->pixels()[(8 * 16 + 8) * 4 + 1] > 200);
    XCTAssertNil([IPRLayer _existingBridgeForCppLayer:layer.get()]);
}

- (void)testCppReplacementReleasesBridgeCaches {
    IPRLayer *layer = [IPRLayer new];
    __weak IPRBlurFilter *releasedFilter;
    __weak IPRLayerImageContent *releasedContent;
    @autoreleasepool {
        IPRBlurFilter *filter = [IPRBlurFilter new];
        IPRLayerImageContent *content = [[IPRLayerImageContent alloc] initWithCGImage:nullptr];
        releasedFilter = filter;
        releasedContent = content;
        layer.filters = @[filter];
        layer.content = content;
        (void)layer.filters;
        [layer _cppLayer]->setFilters({});
        [layer _cppLayer]->setContent(nullptr);
    }
    XCTAssertNil(releasedFilter);
    XCTAssertNil(releasedContent);
    XCTAssertEqual(layer.filters.count, 0u);
    XCTAssertNil(layer.content);
}

- (void)testOutputGetterTracksCppReplacement {
    IPR_REQUIRE_METAL();
    IPRLayerRenderer *bridge = [[IPRLayerRenderer alloc] initWithDevice:MTLCreateSystemDefaultDevice()];
    bridge.waitsForCompletion = YES;
    IPRTestOutput *first = [IPRTestOutput new];
    bridge.output = first;
    XCTAssertEqual(bridge.output, first);
    [bridge _cppRenderer].setOutput(std::make_shared<NativeOutput>());
    XCTAssertNotNil(bridge.output);
    XCTAssertNotEqual(bridge.output, first);
    [bridge _cppRenderer].setOutput(nullptr);
    XCTAssertNil(bridge.output);
}

- (void)testNativeTreeRendersAndInvalidatesWithoutLayerOrFilterBridges {
    IPR_REQUIRE_METAL();
    auto root = std::make_shared<ipr::Layer>();
    root->setBounds({0, 0, 32, 32});
    auto shape = std::make_shared<ipr::ShapeLayer>();
    shape->setBounds({0, 0, 32, 32});
    shape->setPosition({16, 16});
    ipr::path::Data path;
    path.moveTo({4, 4});
    path.lineTo({24, 4});
    path.lineTo({24, 24});
    path.lineTo({4, 24});
    path.close();
    shape->setPath(path);
    shape->setFillColor({1, 0, 0, 1});
    root->addSublayer(shape);
    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(1);
    root->setFilters({blur});
    ipr::metal::LayerRenderer renderer(MTLCreateSystemDefaultDevice());
    renderer.setWaitsForCompletion(true);
    auto output = std::make_shared<NativeOutput>();
    renderer.setLayer(root);
    renderer.setOutput(output);
    renderer.renderIfNeeded();
    XCTAssertEqual(output->frames, 1u);
    const auto first = output->pixels();
    XCTAssertTrue(first[(12 * 32 + 12) * 4 + 2] > 200);
    renderer.renderIfNeeded();
    XCTAssertEqual(output->frames, 1u);
    shape->setFillColor({0, 0, 1, 1});
    renderer.renderIfNeeded();
    XCTAssertEqual(output->frames, 2u);
    XCTAssertTrue(first != output->pixels());
    blur->setRadius(3);
    renderer.renderIfNeeded();
    XCTAssertEqual(output->frames, 3u);
    XCTAssertNil([IPRLayer _existingBridgeForCppLayer:root.get()]);
    XCTAssertNil([IPRLayer _existingBridgeForCppLayer:shape.get()]);
    std::weak_ptr<ipr::Filter> releasedFilter = blur;
    root->setFilters({std::make_shared<ipr::Filter>()});
    blur.reset();
    renderer.renderIfNeeded();
    XCTAssertEqual(output->frames, 4u);
    XCTAssertTrue(releasedFilter.expired());
    const auto rejected = output->pixels();
    XCTAssertTrue(std::all_of(rejected.begin(), rejected.end(), [](uint8_t value) { return value == 0; }));
    root->setFilters({});
    renderer.renderIfNeeded();
    XCTAssertEqual(output->frames, 5u);
    XCTAssertTrue(output->pixels() != rejected);
    registerReplacingFilterPass();
    auto replacing = std::make_shared<ReplacingFilter>();
    registerReplacingFilterPass();
    auto following = std::make_shared<ReplacingFilter>();
    replacing->owner = root;
    root->setFilters({replacing, following});
    renderer.renderIfNeeded();
    XCTAssertTrue(root->filters().empty());
    XCTAssertEqual(replacing->applications, 1u);
    XCTAssertEqual(following->applications, 1u);


}

- (void)testNativeSDFElementChangeUpdatesPixelsWithoutBridges {
    IPR_REQUIRE_METAL();
    auto root = std::make_shared<ipr::SDFLayer>();
    root->setBounds({0, 0, 32, 32});
    // A circle of radius 5 around (8, 8), drawn through the default visualization effect.
    auto element = std::make_shared<ipr::SDFElementLayer>();
    element->setFrame({3, 3, 10, 10});
    element->setCornerRadius(5);
    element->setCornerCurve(ipr::CornerCurve::Circular);
    root->addSublayer(element);
    ipr::metal::LayerRenderer renderer(MTLCreateSystemDefaultDevice());
    renderer.setWaitsForCompletion(true);
    auto output = std::make_shared<NativeOutput>();
    renderer.setLayer(root);
    renderer.setOutput(output);
    renderer.renderIfNeeded();
    auto before = output->pixels();
    // The same circle around (24, 24).
    element->setFrame({19, 19, 10, 10});
    renderer.renderIfNeeded();
    XCTAssertEqual(output->frames, 2u);
    XCTAssertTrue(before != output->pixels());
    XCTAssertNil([IPRLayer _existingBridgeForCppLayer:element.get()]);
}

- (void)testLayerRetainsBuiltInFilterAndImageAfterBridgeRelease {
    std::shared_ptr<ipr::Layer> core;
    __weak IPRLayer *releasedLayer;
    __weak IPRBlurFilter *releasedFilter;
    __weak IPRLayerImageContent *releasedImage;
    @autoreleasepool {
        IPRLayer *layer = [IPRLayer new];
        core = [layer _cppLayer];
        releasedLayer = layer;
        IPRBlurFilter *filter = [IPRBlurFilter new];
        filter.radius = 7;
        releasedFilter = filter;
        layer.filters = @[filter];
        CGImageRef image = IPRCreateTestImage(8, 8, IPRTestImageHalves);
        IPRLayerImageContent *content = [[IPRLayerImageContent alloc] initWithCGImage:image];
        CGImageRelease(image);
        content.scale = 2;
        releasedImage = content;
        layer.content = content;
    }
    XCTAssertNil(releasedLayer);
    XCTAssertNil(releasedFilter);
    XCTAssertNil(releasedImage);
    IPRLayer *restored = [IPRLayer _bridgeForCppLayer:core];
    XCTAssertEqual(((IPRBlurFilter *)restored.filters.firstObject).radius, 7);
    XCTAssertEqual(((IPRLayerImageContent *)restored.content).scale, 2);
    auto filter = std::dynamic_pointer_cast<ipr::BlurFilter>(core->filters().front());
    auto revision = core->rasterRevision();
    filter->setRadius(9);
    XCTAssertEqual(core->rasterRevision(), revision + 1);
    XCTAssertEqual(((IPRBlurFilter *)restored.filters.firstObject).radius, 9);
}
- (void)testBlurFilterOutputBoundsExpansion {
    ipr::BlurFilter blur;
    blur.setRadius(2.5);
    // The blur's domain grows by 3.0 * radius = 7.5 on every side.
    const CGRect expanded = ipr::metal::outputBounds(blur, CGRectMake(2, 3, 10, 20));
    XCTAssertTrue(CGRectEqualToRect(expanded, CGRectMake(-5.5, -4.5, 25, 35)));
    const CGRect flipped = ipr::metal::outputBounds(blur, CGRectMake(2, 3, -10, -20));
    XCTAssertTrue(CGRectEqualToRect(flipped, CGRectMake(-15.5, -24.5, 25, 35)));
    XCTAssertTrue(CGRectIsNull(ipr::metal::outputBounds(blur, CGRectNull)));
    XCTAssertTrue(CGRectIsInfinite(ipr::metal::outputBounds(blur, CGRectInfinite)));
    blur.setRadius(0.0);
    XCTAssertTrue(CGRectEqualToRect(ipr::metal::outputBounds(blur, CGRectMake(2, 3, 10, 20)), CGRectMake(2, 3, 10, 20)));
    blur.setRadius(-3.0);
    XCTAssertTrue(CGRectEqualToRect(ipr::metal::outputBounds(blur, CGRectMake(2, 3, 10, 20)), CGRectMake(2, 3, 10, 20)));
}

- (void)testCommonRendererCreationAndOutputAllocation {
    IPR_REQUIRE_METAL();
    auto layer = std::make_shared<ipr::Layer>();
    layer->setBounds({0, 0, 16, 16});
    layer->setContent(std::make_shared<ipr::ImageContent>(std::make_shared<NativeImageSource>()));
    auto output = std::make_shared<TextureOutput>();
    output->allocateFromContext = true;
    auto renderer = ipr::metal::LayerRenderer::create();
    renderer->setWaitsForCompletion(true);
    XCTAssertTrue(renderer != nullptr);
    if (!renderer) {
        return;
    }
    renderer->setLayer(layer);
    renderer->setOutput(output);
    renderer->renderIfNeeded();
    uint8_t pixel[4] = {};
    [output->target getBytes:pixel bytesPerRow:4 fromRegion:MTLRegionMake2D(8, 8, 1, 1) mipmapLevel:0];
    XCTAssertTrue(pixel[2] > 200);
    renderer->setNeedsRedraw();
    renderer->renderIfNeeded();
    XCTAssertEqual(output->frames, 2u);
}

- (void)testCommonOutputRendersAndSurvivesReplacementDuringCallback {
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    auto descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:16 height:16 mipmapped:NO];
    descriptor.storageMode = MTLStorageModeShared;
    descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    __weak id<MTLTexture> releasedTexture;
    auto output = std::make_shared<TextureOutput>();
    @autoreleasepool {
        id<MTLTexture> texture = [device newTextureWithDescriptor:descriptor];
        releasedTexture = texture;
        output->target = texture;
    }
    @autoreleasepool {
        XCTAssertNotNil(releasedTexture);
    }
    auto layer = std::make_shared<ipr::Layer>();
    layer->setBounds({0, 0, 16, 16});
    layer->setContent(std::make_shared<ipr::ImageContent>(std::make_shared<NativeImageSource>()));
    ipr::metal::LayerRenderer renderer(device);
    renderer.setWaitsForCompletion(true);
    renderer.setLayer(layer);
    renderer.setOutput(output);
    std::weak_ptr<TextureOutput> releasedOutput = output;
    output->beforeDraw = [&]() {
        renderer.setOutput(nullptr);
        XCTAssertFalse(releasedOutput.expired());
    };
    auto target = output->target;
    output.reset();
    @autoreleasepool {
        renderer.renderIfNeeded();
        XCTAssertTrue(releasedOutput.expired());
        XCTAssertTrue(renderer.needsRedraw());
        XCTAssertTrue(renderer.output() == nullptr);
        uint8_t pixel[4] = {};
        [target getBytes:pixel bytesPerRow:4 fromRegion:MTLRegionMake2D(8, 8, 1, 1) mipmapLevel:0];
        XCTAssertTrue(pixel[2] > 200);
        XCTAssertEqual(target.width, 16u);
        XCTAssertEqual(target.height, 16u);
        renderer.renderIfNeeded();
        XCTAssertTrue(renderer.needsRedraw());
        target = nil;
    }
    XCTAssertNil(releasedTexture);
}

- (void)testNativeImageInputSharesExecutionAndReleasesResources {
    IPR_REQUIRE_METAL();
    auto source = std::make_shared<NativeImageSource>();
    auto content = std::make_shared<ipr::ImageContent>(source);
    ipr::metal::LayerRenderer renderer(MTLCreateSystemDefaultDevice());
    renderer.setWaitsForCompletion(true);
    auto implementation = renderer.rasterizerForContent(content);
    XCTAssertEqual(implementation, renderer.rasterizerForContent(content));
    std::weak_ptr<ipr::metal::ContentRasterizer> releasedImplementation = implementation;
    std::weak_ptr<ipr::LayerContent> releasedContent = content;
    auto layer = std::make_shared<ipr::Layer>();
    layer->setBounds({0, 0, 16, 16});
    layer->setContent(content);
    auto output = std::make_shared<NativeOutput>();
    renderer.setLayer(layer);
    renderer.setOutput(output);
    renderer.renderIfNeeded();
    XCTAssertTrue(output->pixels()[(8 * 16 + 8) * 4 + 2] > 200);
    XCTAssertEqual(source->rasterizations, 1u);
    content->setScale(2);
    renderer.renderIfNeeded();
    XCTAssertEqual(output->frames, 2u);
    XCTAssertEqual(source->rasterizations, 1u);
    implementation.reset();
    content.reset();
    layer->setContent(nullptr);
    renderer.renderIfNeeded();
    XCTAssertTrue(releasedImplementation.expired());
    XCTAssertTrue(releasedContent.expired());
}

// backgroundColor draws under contents and sublayers, rounded with the layer's corners
// without clipToBounds. The background is not a sublayer. Checked directly and in an offscreen
// pass, which isolated compositing forces.
- (void)testBackgroundColorDrawsUnderContentAndSublayers {
    IPR_REQUIRE_METAL();
    for (const bool offscreen : {false, true}) {
        auto root = std::make_shared<ipr::Layer>();
        root->setBounds({0, 0, 32, 32});
        auto layer = std::make_shared<ipr::Layer>();
        layer->setFrame({0, 0, 32, 32});
        layer->setCornerRadius(8);
        layer->setBackgroundColor({0, 0, 1, 0.5});
        // A 16 x 16 opaque red image at the center covers 8 through 24 on both axes.
        layer->setContent(std::make_shared<ipr::ImageContent>(std::make_shared<NativeImageSource>()));
        layer->setContentGravity(ipr::ContentGravity::Center);
        layer->setIsolatesCompositing(offscreen);
        auto child = std::make_shared<ipr::Layer>();
        child->setFrame({20, 20, 12, 12});
        child->setBackgroundColor({0, 1, 0, 1});
        layer->addSublayer(child);
        root->addSublayer(layer);
        XCTAssertEqual(layer->sublayers().size(), 1u);
        XCTAssertTrue(layer->backgroundLayer() && layer->backgroundLayer()->superlayer() == layer.get());
        ipr::metal::LayerRenderer renderer(MTLCreateSystemDefaultDevice());
        renderer.setWaitsForCompletion(true);
        auto output = std::make_shared<NativeOutput>();
        renderer.setLayer(root);
        renderer.setOutput(output);
        renderer.renderIfNeeded();
        const auto pixels = output->pixels();
        const auto pixel = [&](int x, int y) { return &pixels[(y * 32 + x) * 4]; };
        // BGRA. The content covers the background completely.
        XCTAssertTrue(pixel(12, 12)[2] > 250 && pixel(12, 12)[0] < 5 && pixel(12, 12)[3] > 250);
        // The background alone: premultiplied half-transparent blue.
        XCTAssertTrue(std::abs(pixel(4, 16)[0] - 128) <= 2 && pixel(4, 16)[2] < 3 && std::abs(pixel(4, 16)[3] - 128) <= 2);
        // Rounded without clipping.
        XCTAssertTrue(pixel(0, 0)[3] < 3);
        // The sublayer draws over the content.
        XCTAssertTrue(pixel(22, 22)[1] > 250 && pixel(22, 22)[2] < 5);
        // A new color and new bounds reach the background.
        layer->setBackgroundColor({1, 1, 1, 1});
        layer->setBounds({0, 0, 16, 32});
        layer->setPosition({8, 16});
        renderer.renderIfNeeded();
        const auto updated = output->pixels();
        // Above the content, inside the new bounds: white; outside them: clear.
        XCTAssertTrue(updated[(4 * 32 + 8) * 4 + 0] > 250 && updated[(4 * 32 + 8) * 4 + 2] > 250);
        XCTAssertTrue(updated[(16 * 32 + 20) * 4 + 3] < 3);
    }
}

- (void)testTranslucentBackgroundColorRoundsOnceAfterBlending {
    IPR_REQUIRE_METAL();
    struct Case {
        ipr::Color below;
        ipr::Color fill;
        int expected[3];
    };
    const Case cases[] = {
        {{1, 1, 1, 1}, {118 / 255.0f, 118 / 255.0f, 128 / 255.0f, 0.12f}, {239, 239, 240}},
        {{28 / 255.0f, 28 / 255.0f, 30 / 255.0f, 1}, {118 / 255.0f, 118 / 255.0f, 128 / 255.0f, 0.24f}, {50, 50, 54}},
    };
    for (const auto &item : cases) {
        for (const bool offscreen : {false, true}) {
            auto root = std::make_shared<ipr::Layer>();
            root->setBounds({0, 0, 32, 32});
            root->setBackgroundColor(item.below);
            auto layer = std::make_shared<ipr::Layer>();
            layer->setFrame({0, 0, 32, 32});
            layer->setCornerRadius(8);
            layer->setBackgroundColor(item.fill);
            layer->setIsolatesCompositing(offscreen);
            root->addSublayer(layer);
            ipr::metal::LayerRenderer renderer(MTLCreateSystemDefaultDevice());
            renderer.setWaitsForCompletion(true);
            auto output = std::make_shared<NativeOutput>();
            renderer.setLayer(root);
            renderer.setOutput(output);
            renderer.renderIfNeeded();
            const auto pixels = output->pixels();
            const uint8_t *pixel = &pixels[(16 * 32 + 16) * 4];
            int expected[3] = {item.expected[0], item.expected[1], item.expected[2]};
            if (offscreen) {
                const float fill[3] = {item.fill.red, item.fill.green, item.fill.blue};
                const float below[3] = {item.below.red, item.below.green, item.below.blue};
                const float alpha = std::round(item.fill.alpha * 255) / 255;
                for (int channel = 0; channel < 3; ++channel) {
                    const float surface = std::round(fill[channel] * item.fill.alpha * 255) / 255;
                    expected[channel] = (int)std::lround((surface + below[channel] * (1 - alpha)) * 255);
                }
            }
            // BGRA.
            XCTAssertEqual(pixel[2], expected[0], @"red, offscreen %d", offscreen);
            XCTAssertEqual(pixel[1], expected[1], @"green, offscreen %d", offscreen);
            XCTAssertEqual(pixel[0], expected[2], @"blue, offscreen %d", offscreen);
        }
    }
}

// On an RGB10A2 destination offscreen surfaces with alpha use RGBA16Unorm.
// An isolated translucent fill is therefore held at 16 bits in its group
// and rounded once, to the destination's ten bits, where an 8-bit group would round it to a level of 255
// first.
- (void)testTenBitDestinationGroupsKeepSixteenBits {
    IPR_REQUIRE_METAL();
    XCTAssertEqual(ipr::metal::intermediatePixelFormat(MTLPixelFormatRGB10A2Unorm), MTLPixelFormatRGBA16Unorm);
    XCTAssertEqual(ipr::metal::intermediatePixelFormat(MTLPixelFormatBGR10A2Unorm), MTLPixelFormatRGBA16Unorm);
    const ipr::Color below = {0.1f, 0.2f, 0.3f, 1};
    const ipr::Color fill = {0.8f, 0.55f, 0.35f, 0.37f};
    auto root = std::make_shared<ipr::Layer>();
    root->setBounds({0, 0, 32, 32});
    root->setBackgroundColor(below);
    auto layer = std::make_shared<ipr::Layer>();
    layer->setFrame({0, 0, 32, 32});
    layer->setCornerRadius(8);
    layer->setBackgroundColor(fill);
    layer->setIsolatesCompositing(true);
    root->addSublayer(layer);
    ipr::metal::LayerRenderer renderer(MTLCreateSystemDefaultDevice());
    renderer.setWaitsForCompletion(true);
    auto output = std::make_shared<NativeOutput>();
    output->pixelFormat = MTLPixelFormatRGB10A2Unorm;
    renderer.setLayer(root);
    renderer.setOutput(output);
    renderer.renderIfNeeded();
    XCTAssertNotNil(output->texture);
    const auto pixels = output->pixels();
    uint32_t word = 0;
    std::memcpy(&word, &pixels[(16 * 32 + 16) * 4], sizeof(word));
    const int actual[3] = {(int)(word & 1023), (int)((word >> 10) & 1023), (int)((word >> 20) & 1023)};
    const float fills[3] = {fill.red, fill.green, fill.blue};
    const float belows[3] = {below.red, below.green, below.blue};
    for (int channel = 0; channel < 3; ++channel) {
        // The group's premultiplied value at 16 bits, then source-over, rounded to ten bits.
        const double held = std::round((double)fills[channel] * fill.alpha * 65535) / 65535;
        const double alpha = std::round((double)fill.alpha * 65535) / 65535;
        const double expected = (held + belows[channel] * (1 - alpha)) * 1023;
        XCTAssertLessThanOrEqual(std::fabs(actual[channel] - expected), 1.0, @"channel %d: %d against %.3f", channel,
            actual[channel], expected);
    }
}

@end
