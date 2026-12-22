//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Encoded contents on WebGPU, as IPREncodedContentTests checks
// them on Metal: a registered encoder's output composites like any content, under a destination-in layer, a
// filter and a mesh transform; luminance-alpha and ten-bit contents read according to their image
// formats; contents sharing an encoder in one frame keep their own parameter blocks; a new block draws the
// next frame.

#include "Support/WebGPUTestSupport.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/EncodedContent.h"
#include "Scene/MeshTransform.h"
#include "WebGPU/Contents/ContentEncoder.h"
#include "WebGPU/Handle.h"
#include "WebGPU/LayerRenderer.h"
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace ipr;
using namespace ipr::webgpu;
using iprtest::requireNoDeviceErrors;
using iprtest::sharedDevice;

namespace {

const char *const kEncoderShader = R"(
struct Varyings {
    @builtin(position) position: vec4f,
};

@group(0) @binding(0) var<uniform> color: vec4f;

@vertex fn encodedContentVertex(@builtin(vertex_index) index: u32) -> Varyings {
    let corner = vec2f(f32((index << 1u) & 2u), f32(index & 2u));
    var result: Varyings;
    result.position = vec4f(corner * 2.0 - 1.0, 0.0, 1.0);
    return result;
}

@fragment fn encodedContentColor(in: Varyings) -> @location(0) vec4f {
    return color;
}
)";

/// The "color" encoder: fills the content with the parameter block's four floats, bound from the
/// renderer's copy of the block, in every format the tests use.
struct ColorEncoder {
    WGPUDevice device = nullptr;
    ShaderModuleHandle shader;
    BindGroupLayoutHandle bindingLayout;
    Handle<WGPUPipelineLayout, wgpuPipelineLayoutRelease, wgpuPipelineLayoutAddRef> layout;
    std::map<uint32_t, RenderPipelineHandle> pipelines;

    explicit ColorEncoder(WGPUDevice device) : device(device) {
        WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
        source.code = stringView(kEncoderShader);
        WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        shaderDescriptor.nextInChain = &source.chain;
        shader = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device, &shaderDescriptor));
        WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entry.binding = 0;
        entry.visibility = WGPUShaderStage_Fragment;
        entry.buffer.type = WGPUBufferBindingType_Uniform;
        entry.buffer.minBindingSize = 16;
        WGPUBindGroupLayoutDescriptor bindingDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        bindingDescriptor.entryCount = 1;
        bindingDescriptor.entries = &entry;
        bindingLayout = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device, &bindingDescriptor));
        WGPUBindGroupLayout layouts[] = {bindingLayout.get()};
        WGPUPipelineLayoutDescriptor layoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        layoutDescriptor.bindGroupLayoutCount = 1;
        layoutDescriptor.bindGroupLayouts = layouts;
        layout = decltype(layout)(wgpuDeviceCreatePipelineLayout(device, &layoutDescriptor));
        for (const WGPUTextureFormat format : {WGPUTextureFormat_BGRA8Unorm, WGPUTextureFormat_RG16Float, WGPUTextureFormat_RGB10A2Unorm}) {
            WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
            target.format = format;
            target.writeMask = WGPUColorWriteMask_All;
            WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
            fragment.module = shader.get();
            fragment.entryPoint = stringView("encodedContentColor");
            fragment.targetCount = 1;
            fragment.targets = &target;
            WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
            descriptor.layout = layout.get();
            descriptor.vertex.module = shader.get();
            descriptor.vertex.entryPoint = stringView("encodedContentVertex");
            descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleList;
            descriptor.multisample.count = 1;
            descriptor.multisample.mask = 0xFFFFFFFF;
            descriptor.fragment = &fragment;
            pipelines.emplace(static_cast<uint32_t>(format), RenderPipelineHandle(wgpuDeviceCreateRenderPipeline(device, &descriptor)));
        }
    }

    void encode(const ContentEncoderArguments &arguments) const {
        const auto found = pipelines.find(static_cast<uint32_t>(arguments.format));
        if (found == pipelines.end() || !arguments.parameterBuffer) {
            return;
        }
        WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
        entry.binding = 0;
        entry.buffer = arguments.parameterBuffer;
        entry.offset = arguments.parameterOffset;
        entry.size = arguments.parameterSize;
        WGPUBindGroupDescriptor descriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        descriptor.layout = bindingLayout.get();
        descriptor.entryCount = 1;
        descriptor.entries = &entry;
        const BindGroupHandle group(wgpuDeviceCreateBindGroup(device, &descriptor));
        wgpuRenderPassEncoderSetPipeline(arguments.pass, found->second.get());
        wgpuRenderPassEncoderSetBindGroup(arguments.pass, 0, group.get(), 0, nullptr);
        wgpuRenderPassEncoderDraw(arguments.pass, 3, 1, 0, 0);
    }
};

void registerColorEncoder(WGPUDevice device) {
    static std::shared_ptr<ColorEncoder> encoder = std::make_shared<ColorEncoder>(device);
    ContentEncoder registration;
    registration.encode = [held = encoder](const ContentEncoderArguments &arguments) {
        held->encode(arguments);
    };
    registerContentEncoder(device, "color", std::move(registration));
}

std::vector<uint8_t> colorBlock(std::array<float, 4> color) {
    std::vector<uint8_t> bytes(sizeof(color));
    std::memcpy(bytes.data(), color.data(), sizeof(color));
    return bytes;
}

/// A renderer drawing into a 32 × 32 BGRA8 texture at scale 1.
struct Fixture {
    std::shared_ptr<Device> device{&sharedDevice(), [](Device *) {}};
    std::shared_ptr<TextureOutput> output = std::make_shared<TextureOutput>(*device, 32, 32);
    webgpu::LayerRenderer renderer{device};
    std::shared_ptr<Layer> root = layer(Rect(0, 0, 32, 32));

    Fixture() {
        registerColorEncoder(device->device());
        renderer.setRenderScale(1);
        renderer.setLayer(root);
        renderer.setOutput(output);
    }

    static std::shared_ptr<Layer> layer(Rect frame) {
        auto result = std::make_shared<Layer>();
        result->setFrame(frame);
        return result;
    }

    static std::pair<std::shared_ptr<Layer>, std::shared_ptr<EncodedContent>> encodedLayer(Rect frame, std::array<float, 4> color) {
        auto result = layer(frame);
        auto content = std::make_shared<EncodedContent>("color");
        content->setParameters(colorBlock(color));
        result->setContent(content);
        return {result, content};
    }

    TextureContents render() {
        CHECK(renderer.renderIfNeeded());
        auto contents = iprtest::readTexture(*device, *output->texture());
        iprtest::require(contents.has_value(), "the output could not be read back");
        return std::move(*contents);
    }
};

bool near(const TextureContents &contents, uint32_t x, uint32_t y, std::array<int, 4> bgra, int tolerance = 2) {
    const uint8_t *texel = contents.texel(x, y);
    for (size_t channel = 0; channel < 4; ++channel) {
        if (std::abs(static_cast<int>(texel[channel]) - bgra[channel]) > tolerance) {
            std::fprintf(stderr, "texel (%u, %u) is %d %d %d %d (BGRA), expected %d %d %d %d\n", x, y, texel[0], texel[1], texel[2],
                texel[3], bgra[0], bgra[1], bgra[2], bgra[3]);
            return false;
        }
    }
    return true;
}

void testEncoderOutputCompositesLikeContents() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto [layer, content] = Fixture::encodedLayer(Rect(8, 8, 16, 16), {0.2f, 0.4f, 0.6f, 1});
    fixture.root->addSublayer(layer);
    // A second content of the same encoder in the same frame keeps its own block.
    auto [translucent, translucentContent] = Fixture::encodedLayer(Rect(0, 24, 8, 8), {1, 0, 0, 1});
    translucent->setOpacity(0.5);
    fixture.root->addSublayer(translucent);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 16, 16, {153, 102, 51, 255}));
    CHECK(near(contents, 23, 23, {153, 102, 51, 255}));
    CHECK(near(contents, 2, 2, {0, 0, 0, 0}));
    CHECK(near(contents, 4, 28, {0, 0, 128, 128}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageConflictCount(), 0u);
    requireNoDeviceErrors(errors);
}

void testDestinationInLayerMasksEncodedContent() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto group = Fixture::layer(Rect(0, 0, 32, 32));
    group->setIsolatesCompositing(true);
    auto [layer, content] = Fixture::encodedLayer(Rect(0, 0, 32, 32), {1, 0, 0, 1});
    group->addSublayer(layer);
    auto mask = Fixture::layer(Rect(0, 0, 16, 32));
    mask->setBackgroundColor({1, 1, 1, 1});
    mask->setCompositingMode(CompositingMode::DestinationIn);
    group->addSublayer(mask);
    fixture.root->addSublayer(group);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 8, 16, {0, 0, 255, 255}));
    CHECK(near(contents, 24, 16, {0, 0, 0, 0}));
    requireNoDeviceErrors(errors);
}

void testFilterAppliesToEncodedContent() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto [layer, content] = Fixture::encodedLayer(Rect(0, 0, 32, 32), {1, 0, 0, 1});
    auto filter = std::make_shared<ColorMatrixFilter>();
    ColorMatrix swap;
    swap.m11 = 0;
    swap.m13 = 1;
    swap.m31 = 1;
    swap.m33 = 0;
    filter->setColorMatrix(swap);
    layer->setFilters({filter});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 16, 16, {255, 0, 0, 255}));
    requireNoDeviceErrors(errors);
}

void testMeshTransformAppliesToEncodedContent() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto [layer, content] = Fixture::encodedLayer(Rect(0, 0, 32, 32), {0, 1, 0, 1});
    std::vector<MeshVertex> vertices = {
        {{0, 0}, {0, 0, 0}},
        {{1, 0}, {0.5f, 0, 0}},
        {{1, 1}, {0.5f, 1, 0}},
        {{0, 1}, {0, 1, 0}},
    };
    layer->setMeshTransform(MeshTransform::create(std::move(vertices), {MeshFace{{0, 1, 2, 3}, {0, 0, 0, 0}}}));
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 8, 16, {0, 255, 0, 255}));
    CHECK(near(contents, 24, 16, {0, 0, 0, 0}));
    requireNoDeviceErrors(errors);
}

void testLuminanceAlphaContentReadsAsPremultipliedGray() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto [layer, content] = Fixture::encodedLayer(Rect(0, 0, 32, 32), {0.25f, 0.5f, 0, 0});
    content->setPixelFormat(PixelFormat::RG16Float);
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 16, 16, {64, 64, 64, 128}));
    requireNoDeviceErrors(errors);
}

void testTenBitAndOpaqueContentsAreOpaque() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto [layer, content] = Fixture::encodedLayer(Rect(0, 0, 32, 32), {1, 0, 0, 0});
    content->setPixelFormat(PixelFormat::RGB10A2Unorm);
    fixture.root->addSublayer(layer);
    auto [opaque, opaqueContent] = Fixture::encodedLayer(Rect(0, 0, 8, 8), {0, 0.5f, 0, 0.5f});
    opaqueContent->setAlpha(EncodedContentAlpha::Opaque);
    fixture.root->addSublayer(opaque);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 16, 16, {0, 0, 255, 255}));
    CHECK(near(contents, 4, 4, {0, 128, 0, 255}));
    requireNoDeviceErrors(errors);
}

void testNewParameterBlockDrawsTheNextFrame() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto [layer, content] = Fixture::encodedLayer(Rect(0, 0, 32, 32), {1, 0, 0, 1});
    fixture.root->addSublayer(layer);
    CHECK(near(fixture.render(), 16, 16, {0, 0, 255, 255}));
    content->setParameters(colorBlock({0, 0, 1, 1}));
    CHECK(near(fixture.render(), 16, 16, {255, 0, 0, 255}));
    CHECK_EQUAL(fixture.renderer.submittedFrameCount(), 2u);
    requireNoDeviceErrors(errors);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"EncoderOutputCompositesLikeContents", testEncoderOutputCompositesLikeContents},
        {"DestinationInLayerMasksEncodedContent", testDestinationInLayerMasksEncodedContent},
        {"FilterAppliesToEncodedContent", testFilterAppliesToEncodedContent},
        {"MeshTransformAppliesToEncodedContent", testMeshTransformAppliesToEncodedContent},
        {"LuminanceAlphaContentReadsAsPremultipliedGray", testLuminanceAlphaContentReadsAsPremultipliedGray},
        {"TenBitAndOpaqueContentsAreOpaque", testTenBitAndOpaqueContentsAreOpaque},
        {"NewParameterBlockDrawsTheNextFrame", testNewParameterBlockDrawsTheNextFrame},
    });
}
