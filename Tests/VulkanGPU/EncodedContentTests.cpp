//
//  Created by ktiays on 2026/11/17.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Encoded contents on Vulkan, as IPREncodedContentTests checks
// them on Metal: a registered encoder's output composites like any content, under a destination-in layer, a
// filter and a mesh transform; luminance-alpha and ten-bit contents read according to their image
// formats; contents sharing an encoder in one frame keep their own parameter blocks; a new block draws the
// next frame.

#include "Support/VulkanTestSupport.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/EncodedContent.h"
#include "Scene/MeshTransform.h"
#include "Vulkan/Contents/ContentEncoder.h"
#include "Vulkan/DescriptorArena.h"
#include "Vulkan/LayerRenderer.h"
#include "Vulkan/PixelFormat.h"
#include "Vulkan/ShaderModule.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace ipr;
using namespace ipr::vulkan;
using iprtest::ReadbackContents;
using iprtest::requireNoValidationIssues;
using iprtest::sharedDevicePtr;

namespace {

const uint32_t kEncodedContentVertSpv[] =
#include "VulkanTestShaders/EncodedContentTest.vert.inc"
;

const uint32_t kEncodedContentFragSpv[] =
#include "VulkanTestShaders/EncodedContentTest.frag.inc"
;

/// The "color" encoder: fills the content with the parameter block's four floats, bound from the
/// renderer's copy of the block, in every format the tests use.
struct ColorEncoder {
    Device &device;
    ShaderModule vertModule;
    ShaderModule fragModule;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    std::map<VkFormat, VkRenderPass> renderPasses;
    std::map<VkFormat, VkPipeline> pipelines;

    explicit ColorEncoder(Device &dev)
        : device(dev),
          vertModule(dev.device()),
          fragModule(dev.device()) {
        vertModule.create(kEncodedContentVertSpv);
        fragModule.create(kEncodedContentFragSpv);

        VkDescriptorSetLayoutBinding binding{};
        binding.binding = 0;
        binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo setInfo{};
        setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        setInfo.bindingCount = 1;
        setInfo.pBindings = &binding;
        vkCreateDescriptorSetLayout(device.device(), &setInfo, nullptr, &setLayout);

        VkPipelineLayoutCreateInfo layoutInfo{};
        layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &setLayout;
        vkCreatePipelineLayout(device.device(), &layoutInfo, nullptr, &pipelineLayout);

        const PixelFormat formats[] = {
            PixelFormat::BGRA8Unorm,
            PixelFormat::RG16Float,
            PixelFormat::RGB10A2Unorm,
        };
        for (PixelFormat pixelFormat : formats) {
            const VkFormat format = imageFormat(pixelFormat, device.capabilities());
            if (format == VK_FORMAT_UNDEFINED || pipelines.contains(format)) {
                continue;
            }
            VkRenderPass renderPass = createContentEncoderRenderPass(device.device(), format);
            if (renderPass == VK_NULL_HANDLE) {
                continue;
            }
            renderPasses.emplace(format, renderPass);

            VkPipelineShaderStageCreateInfo stages[2]{};
            stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
            stages[0].module = vertModule.handle();
            stages[0].pName = "main";
            stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[1].module = fragModule.handle();
            stages[1].pName = "main";

            VkPipelineVertexInputStateCreateInfo vertexInput{};
            vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

            VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
            inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
            inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

            VkPipelineViewportStateCreateInfo viewportState{};
            viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
            viewportState.viewportCount = 1;
            viewportState.scissorCount = 1;

            VkPipelineRasterizationStateCreateInfo rasterization{};
            rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            rasterization.polygonMode = VK_POLYGON_MODE_FILL;
            rasterization.cullMode = VK_CULL_MODE_NONE;
            rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rasterization.lineWidth = 1.0f;

            VkPipelineMultisampleStateCreateInfo multisample{};
            multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
            multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

            VkPipelineColorBlendAttachmentState blendAttachment{};
            blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

            VkPipelineColorBlendStateCreateInfo colorBlend{};
            colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            colorBlend.attachmentCount = 1;
            colorBlend.pAttachments = &blendAttachment;

            const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dynamicState{};
            dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
            dynamicState.dynamicStateCount = 2;
            dynamicState.pDynamicStates = dynamicStates;

            VkGraphicsPipelineCreateInfo pipelineInfo{};
            pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            pipelineInfo.stageCount = 2;
            pipelineInfo.pStages = stages;
            pipelineInfo.pVertexInputState = &vertexInput;
            pipelineInfo.pInputAssemblyState = &inputAssembly;
            pipelineInfo.pViewportState = &viewportState;
            pipelineInfo.pRasterizationState = &rasterization;
            pipelineInfo.pMultisampleState = &multisample;
            pipelineInfo.pColorBlendState = &colorBlend;
            pipelineInfo.pDynamicState = &dynamicState;
            pipelineInfo.layout = pipelineLayout;
            pipelineInfo.renderPass = renderPass;
            pipelineInfo.subpass = 0;

            VkPipeline created = VK_NULL_HANDLE;
            if (vkCreateGraphicsPipelines(device.device(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &created) == VK_SUCCESS) {
                pipelines.emplace(format, created);
            }
        }
    }

    ~ColorEncoder() {
        VkDevice vkDevice = device.device();
        if (vkDevice == VK_NULL_HANDLE) {
            return;
        }
        for (const auto &entry : pipelines) {
            vkDestroyPipeline(vkDevice, entry.second, nullptr);
        }
        for (const auto &entry : renderPasses) {
            vkDestroyRenderPass(vkDevice, entry.second, nullptr);
        }
        if (pipelineLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(vkDevice, pipelineLayout, nullptr);
        }
        if (setLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(vkDevice, setLayout, nullptr);
        }
    }

    void encode(const ContentEncoderArguments &arguments) const {
        const auto found = pipelines.find(arguments.format);
        if (found == pipelines.end() || arguments.parameterBuffer == VK_NULL_HANDLE || !arguments.descriptors) {
            return;
        }
        const VkDescriptorSet set = arguments.descriptors->allocate(setLayout, {
            DescriptorBinding::uniformBuffer(0, arguments.parameterBuffer, arguments.parameterOffset, arguments.parameterSize),
        });
        if (set == VK_NULL_HANDLE) {
            return;
        }
        vkCmdBindPipeline(arguments.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, found->second);
        vkCmdBindDescriptorSets(arguments.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &set, 0, nullptr);
        vkCmdDraw(arguments.commandBuffer, 3, 1, 0, 0);
    }
};

void registerColorEncoder(Device &device) {
    static std::shared_ptr<ColorEncoder> encoder = std::make_shared<ColorEncoder>(device);
    ContentEncoder registration;
    registration.encode = [held = encoder](const ContentEncoderArguments &arguments) {
        held->encode(arguments);
    };
    registerContentEncoder(device.device(), "color", std::move(registration));
}

std::vector<uint8_t> colorBlock(std::array<float, 4> color) {
    std::vector<uint8_t> bytes(sizeof(color));
    std::memcpy(bytes.data(), color.data(), sizeof(color));
    return bytes;
}

/// A renderer drawing into a 32 x 32 offscreen image at scale 1.
struct Fixture {
    std::shared_ptr<Device> device = sharedDevicePtr();
    std::shared_ptr<OffscreenOutput> output = std::make_shared<OffscreenOutput>(*device, 32, 32);
    vulkan::LayerRenderer renderer{device};
    std::shared_ptr<Layer> root = layer(Rect(0, 0, 32, 32));

    Fixture() {
        registerColorEncoder(*device);
        renderer.setRenderScale(1);
        renderer.setLayer(root);
        renderer.setOutput(output);
        renderer.frameEncoder().setAuditsDeclarations(true);
        renderer.frameEncoder().setValidatesUsages(true);
    }

    static std::shared_ptr<Layer> layer(Rect frame) {
        auto result = std::make_shared<Layer>();
        result->setFrame(frame);
        return result;
    }

    static std::pair<std::shared_ptr<Layer>, std::shared_ptr<EncodedContent>> encodedLayer(
        Rect frame,
        std::array<float, 4> color
    ) {
        auto result = layer(frame);
        auto content = std::make_shared<EncodedContent>("color");
        content->setParameters(colorBlock(color));
        result->setContent(content);
        return {result, content};
    }

    ReadbackContents render() {
        CHECK(renderer.renderIfNeeded());
        const FrameEncoder &encoder = renderer.frameEncoder();
        CHECK_EQUAL(encoder.undeclaredAccessCount(), 0u);
        CHECK_EQUAL(encoder.uncoveredAccessCount(), 0u);
        CHECK_EQUAL(encoder.usageDefectCount(), 0u);
        CHECK_EQUAL(encoder.usageConflictCount(), 0u);
        auto contents = iprtest::readImageLevel(*device, *output->image());
        iprtest::require(contents.has_value(), "the output could not be read back");
        return std::move(*contents);
    }
};

bool nearRGBA(const ReadbackContents &contents, uint32_t x, uint32_t y, std::array<int, 4> rgba, int tolerance = 2) {
    const auto actual = contents.rgba(x, y);
    for (size_t channel = 0; channel < 4; ++channel) {
        if (std::abs(static_cast<int>(actual[channel]) - rgba[channel]) > tolerance) {
            std::fprintf(
                stderr,
                "texel (%u, %u) is %d %d %d %d (RGBA), expected %d %d %d %d\n",
                x,
                y,
                actual[0],
                actual[1],
                actual[2],
                actual[3],
                rgba[0],
                rgba[1],
                rgba[2],
                rgba[3]
            );
            return false;
        }
    }
    return true;
}

void testEncoderOutputCompositesLikeContents() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto [layer, content] = Fixture::encodedLayer(Rect(8, 8, 16, 16), {0.2f, 0.4f, 0.6f, 1});
    fixture.root->addSublayer(layer);
    // A second content of the same encoder in the same frame keeps its own block.
    auto [translucent, translucentContent] = Fixture::encodedLayer(Rect(0, 24, 8, 8), {1, 0, 0, 1});
    translucent->setOpacity(0.5);
    fixture.root->addSublayer(translucent);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 16, 16, {51, 102, 153, 255}));
    CHECK(nearRGBA(contents, 23, 23, {51, 102, 153, 255}));
    CHECK(nearRGBA(contents, 2, 2, {0, 0, 0, 0}));
    CHECK(nearRGBA(contents, 4, 28, {128, 0, 0, 128}));
    requireNoValidationIssues(baseline);
}

void testDestinationInLayerMasksEncodedContent() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto group = Fixture::layer(Rect(0, 0, 32, 32));
    group->setIsolatesCompositing(true);
    auto [layer, content] = Fixture::encodedLayer(Rect(0, 0, 32, 32), {1, 0, 0, 1});
    group->addSublayer(layer);
    auto mask = Fixture::layer(Rect(0, 0, 16, 32));
    mask->setBackgroundColor({1, 1, 1, 1});
    mask->setCompositingMode(CompositingMode::DestinationIn);
    group->addSublayer(mask);
    fixture.root->addSublayer(group);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 8, 16, {255, 0, 0, 255}));
    CHECK(nearRGBA(contents, 24, 16, {0, 0, 0, 0}));
    requireNoValidationIssues(baseline);
}

void testFilterAppliesToEncodedContent() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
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
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 16, 16, {0, 0, 255, 255}));
    requireNoValidationIssues(baseline);
}

void testMeshTransformAppliesToEncodedContent() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto [layer, content] = Fixture::encodedLayer(Rect(0, 0, 32, 32), {0, 1, 0, 1});
    std::vector<MeshVertex> vertices = {
        {{0, 0}, {0, 0, 0}},
        {{1, 0}, {0.5f, 0, 0}},
        {{1, 1}, {0.5f, 1, 0}},
        {{0, 1}, {0, 1, 0}},
    };
    layer->setMeshTransform(MeshTransform::create(std::move(vertices), {MeshFace{{0, 1, 2, 3}, {0, 0, 0, 0}}}));
    fixture.root->addSublayer(layer);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 8, 16, {0, 255, 0, 255}));
    CHECK(nearRGBA(contents, 24, 16, {0, 0, 0, 0}));
    requireNoValidationIssues(baseline);
}

void testLuminanceAlphaContentReadsAsPremultipliedGray() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto [layer, content] = Fixture::encodedLayer(Rect(0, 0, 32, 32), {0.25f, 0.5f, 0, 0});
    content->setPixelFormat(PixelFormat::RG16Float);
    fixture.root->addSublayer(layer);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 16, 16, {64, 64, 64, 128}));
    requireNoValidationIssues(baseline);
}

void testTenBitAndOpaqueContentsAreOpaque() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto [layer, content] = Fixture::encodedLayer(Rect(0, 0, 32, 32), {1, 0, 0, 0});
    content->setPixelFormat(PixelFormat::RGB10A2Unorm);
    fixture.root->addSublayer(layer);
    auto [opaque, opaqueContent] = Fixture::encodedLayer(Rect(0, 0, 8, 8), {0, 0.5f, 0, 0.5f});
    opaqueContent->setAlpha(EncodedContentAlpha::Opaque);
    fixture.root->addSublayer(opaque);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 16, 16, {255, 0, 0, 255}));
    CHECK(nearRGBA(contents, 4, 4, {0, 128, 0, 255}));
    requireNoValidationIssues(baseline);
}

void testNewParameterBlockDrawsTheNextFrame() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto [layer, content] = Fixture::encodedLayer(Rect(0, 0, 32, 32), {1, 0, 0, 1});
    fixture.root->addSublayer(layer);
    CHECK(nearRGBA(fixture.render(), 16, 16, {255, 0, 0, 255}));
    content->setParameters(colorBlock({0, 0, 1, 1}));
    CHECK(nearRGBA(fixture.render(), 16, 16, {0, 0, 255, 255}));
    CHECK_EQUAL(fixture.renderer.submittedFrameCount(), 2u);
    requireNoValidationIssues(baseline);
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
