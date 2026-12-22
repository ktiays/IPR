//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/SDF/SDFFieldPass.h"
#include "Vulkan/PixelFormat.h"
#include "Vulkan/SDF/SDFUniforms.h"
#include <algorithm>
#include <cstring>
#include <span>
#include <type_traits>
#include <variant>

namespace ipr::vulkan {

using rendering::SurfaceRef;

namespace {

const uint32_t kSDFElementVertSpv[] =
    #include "Shaders/SDFElement.vert.inc"
    ;

const uint32_t kSDFElementWriteFragSpv[] =
    #include "Shaders/SDFElementWrite.frag.inc"
    ;

const uint32_t kSDFElementBlendFragSpv[] =
    #include "Shaders/SDFElementBlend.frag.inc"
    ;

const uint32_t kSDFElementInputFragSpv[] =
    #include "Shaders/SDFElementInput.frag.inc"
    ;

const uint32_t kSDFEffectVertSpv[] =
    #include "Shaders/SDFEffect.vert.inc"
    ;

const uint32_t kSDFEffect0FragSpv[] =
    #include "Shaders/SDFEffect0.frag.inc"
    ;

const uint32_t kSDFEffect1FragSpv[] =
    #include "Shaders/SDFEffect1.frag.inc"
    ;

const uint32_t kSDFEffect2FragSpv[] =
    #include "Shaders/SDFEffect2.frag.inc"
    ;

const uint32_t kSDFEffect3FragSpv[] =
    #include "Shaders/SDFEffect3.frag.inc"
    ;

template <typename Data>
std::vector<uint8_t> bytesOf(const Data &data) {
    const auto *begin = reinterpret_cast<const uint8_t *>(&data);
    return std::vector<uint8_t>(begin, begin + sizeof(data));
}

BufferAllocation upload(BlurContext &context, const void *bytes, size_t size) {
    const size_t alignedSize = (size + 15) & ~size_t{15};
    const BufferAllocation allocation = context.uploads.allocate(
        alignedSize,
        context.device.capabilities().minStorageBufferOffsetAlignment
    );
    if (allocation) {
        std::memset(allocation.mapped, 0, allocation.size);
        std::memcpy(allocation.mapped, bytes, size);
    }
    return allocation;
}

bool createSingleSetLayout(
    VkDevice device,
    std::span<const VkDescriptorSetLayoutBinding> bindings,
    VkDescriptorSetLayout &outSetLayout,
    VkPipelineLayout &outPipelineLayout
) {
    VkDescriptorSetLayoutCreateInfo setInfo{};
    setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setInfo.bindingCount = static_cast<uint32_t>(bindings.size());
    setInfo.pBindings = bindings.data();
    if (vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &outSetLayout) != VK_SUCCESS) {
        return false;
    }
    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &outSetLayout;
    return vkCreatePipelineLayout(device, &layoutInfo, nullptr, &outPipelineLayout) == VK_SUCCESS;
}

} // namespace

std::vector<SDFEffectOperationData> sdfEffectOperations(const rendering::SDFEffectDraws &draws) {
    std::vector<SDFEffectOperationData> operations;
    operations.reserve(draws.operations.size());
    for (const auto &operation : draws.operations) {
        operations.push_back(std::visit(
            [&](const auto &values) -> SDFEffectOperationData {
                using Values = std::decay_t<decltype(values)>;
                if constexpr (std::is_same_v<Values, rendering::SDFGlassDisplacementDraw>) {
                    return {0, bytesOf(sdfGlassDisplacementData(draws.field, values))};
                } else if constexpr (std::is_same_v<Values, rendering::SDFKeyFillHighlightDraw>) {
                    return {1, bytesOf(sdfKeyFillHighlightData(draws.field, values))};
                } else if constexpr (std::is_same_v<Values, rendering::SDFDiffuseKeyFillHighlightDraw>) {
                    return {2, bytesOf(sdfDiffuseKeyFillHighlightData(draws.field, values))};
                } else {
                    return {3, bytesOf(sdfVisualizationData(draws.field, values))};
                }
            },
            operation
        ));
    }
    return operations;
}

SDFFieldPipelines::SDFFieldPipelines(Device &device, FrameEncoder &encoder)
    : device_(device),
      encoder_(encoder),
      elementVert_(device.device()),
      elementWriteFrag_(device.device()),
      elementBlendFrag_(device.device()),
      elementInputFrag_(device.device()),
      effectVert_(device.device()),
      effectFrags_{
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device())
      } {}

SDFFieldPipelines::~SDFFieldPipelines() {
    VkDevice vkDevice = device_.device();
    for (auto &[key, pipeline] : pipelines_) {
        if (pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(vkDevice, pipeline, nullptr);
        }
    }
    for (VkPipelineLayout layout : {writePipelineLayout_, readPipelineLayout_, inputPipelineLayout_, effectPipelineLayout_}) {
        if (layout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(vkDevice, layout, nullptr);
        }
    }
    for (VkDescriptorSetLayout layout : {writeLayout_, readLayout_, inputLayout_, effectLayout_}) {
        if (layout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(vkDevice, layout, nullptr);
        }
    }
}

bool SDFFieldPipelines::ensureInitialized() {
    if (initialized_) {
        return effectPipelineLayout_ != VK_NULL_HANDLE;
    }
    initialized_ = true;

    if (elementVert_.create(std::span<const uint32_t>(kSDFElementVertSpv)) != VK_SUCCESS ||
        elementWriteFrag_.create(std::span<const uint32_t>(kSDFElementWriteFragSpv)) != VK_SUCCESS ||
        elementBlendFrag_.create(std::span<const uint32_t>(kSDFElementBlendFragSpv)) != VK_SUCCESS ||
        elementInputFrag_.create(std::span<const uint32_t>(kSDFElementInputFragSpv)) != VK_SUCCESS ||
        effectVert_.create(std::span<const uint32_t>(kSDFEffectVertSpv)) != VK_SUCCESS ||
        effectFrags_[0].create(std::span<const uint32_t>(kSDFEffect0FragSpv)) != VK_SUCCESS ||
        effectFrags_[1].create(std::span<const uint32_t>(kSDFEffect1FragSpv)) != VK_SUCCESS ||
        effectFrags_[2].create(std::span<const uint32_t>(kSDFEffect2FragSpv)) != VK_SUCCESS ||
        effectFrags_[3].create(std::span<const uint32_t>(kSDFEffect3FragSpv)) != VK_SUCCESS) {
        return false;
    }

    VkDevice vkDevice = device_.device();
    const VkShaderStageFlags bothStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    const VkDescriptorSetLayoutBinding writeBindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, bothStages, nullptr},
    };
    const VkDescriptorSetLayoutBinding readBindings[3] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, bothStages, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    const VkDescriptorSetLayoutBinding inputBindings[3] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, bothStages, nullptr},
        {2, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    const VkDescriptorSetLayoutBinding effectBindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };

    return createSingleSetLayout(vkDevice, writeBindings, writeLayout_, writePipelineLayout_) &&
        createSingleSetLayout(vkDevice, readBindings, readLayout_, readPipelineLayout_) &&
        createSingleSetLayout(vkDevice, inputBindings, inputLayout_, inputPipelineLayout_) &&
        createSingleSetLayout(vkDevice, effectBindings, effectLayout_, effectPipelineLayout_);
}

VkPipeline SDFFieldPipelines::elementPipeline(ElementFragment kind) {
    const uint64_t key = (uint64_t{1} << 40) | static_cast<uint64_t>(kind);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second;
    }
    if (!ensureInitialized() ||
        !device_.capabilities().supportsFormat(VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) {
        return VK_NULL_HANDLE;
    }
    const bool programmablePass =
        kind == ElementFragment::writeInput ||
        kind == ElementFragment::unionInput ||
        kind == ElementFragment::subtractionInput;
    const RenderPassMode passMode = programmablePass ? RenderPassMode::programmableBlend : RenderPassMode::standard;
    VkRenderPass renderPass = encoder_.compatibleRenderPass(VK_FORMAT_R16G16B16A16_SFLOAT, passMode);
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    const bool writesOnly = kind == ElementFragment::write || kind == ElementFragment::writeInput;
    const bool readsInput = kind == ElementFragment::unionInput || kind == ElementFragment::subtractionInput;
    const uint32_t blendKind =
        (kind == ElementFragment::subtractionTexture || kind == ElementFragment::subtractionInput) ? 1u : 0u;
    const VkSpecializationMapEntry specEntry{0, 0, sizeof(uint32_t)};
    VkSpecializationInfo specInfo{};
    specInfo.mapEntryCount = 1;
    specInfo.pMapEntries = &specEntry;
    specInfo.dataSize = sizeof(uint32_t);
    specInfo.pData = &blendKind;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = elementVert_.handle();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    if (writesOnly) {
        stages[1].module = elementWriteFrag_.handle();
    } else if (readsInput) {
        stages[1].module = elementInputFrag_.handle();
    } else {
        stages[1].module = elementBlendFrag_.handle();
    }
    stages[1].pName = "main";
    if (!writesOnly) {
        stages[1].pSpecializationInfo = &specInfo;
    }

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
    blendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    if (programmablePass) {
        #if defined( VK_EXT_rasterization_order_attachment_access )
        colorBlend.flags = VK_PIPELINE_COLOR_BLEND_STATE_CREATE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_BIT_EXT;
        #endif
    }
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
    pipelineInfo.layout = writesOnly
        ? writePipelineLayout_
        : (readsInput ? inputPipelineLayout_ : readPipelineLayout_);
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    pipelines_.emplace(key, created);
    return created;
}

VkPipeline SDFFieldPipelines::effectPipeline(uint32_t kind, VkFormat format, bool blends) {
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | (static_cast<uint64_t>(kind) << 1) | (blends ? 1 : 0);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second;
    }
    if (!ensureInitialized() || kind >= 4 || format == VK_FORMAT_UNDEFINED ||
        !device_.capabilities().supportsFormat(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, blends)) {
        return VK_NULL_HANDLE;
    }
    VkRenderPass renderPass = encoder_.compatibleRenderPass(format);
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = effectVert_.handle();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = effectFrags_[kind].handle();
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;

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
    blendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (blends) {
        blendAttachment.blendEnable = VK_TRUE;
        blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
        blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
    }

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
    pipelineInfo.layout = effectPipelineLayout_;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    pipelines_.emplace(key, created);
    return created;
}

bool SDFFieldPipelines::drawField(
    BlurContext &context,
    const rendering::SDFFieldDraw &draw,
    const SurfaceRef &target,
    std::string &failure
) {
    const Image *targetImage = image(target);
    if (!targetImage) {
        failure = "the field surface is missing";
        return false;
    }
    const uint32_t scissorWidth = std::min(draw.scissorWidth, targetImage->width());
    const uint32_t scissorHeight = std::min(draw.scissorHeight, targetImage->height());
    rendering::SDFFieldDraw clampedDraw = draw;
    clampedDraw.scissorWidth = scissorWidth;
    clampedDraw.scissorHeight = scissorHeight;
    const std::vector<rendering::SDFFieldPassBatch> batches = rendering::sdfFieldPassBatches(clampedDraw);

    std::vector<bool> elementReads(draw.elements.size(), false);
    bool anyReads = false;
    for (const rendering::SDFFieldPassBatch &batch : batches) {
        for (const rendering::SDFFieldElementStep &step : batch.steps) {
            elementReads[step.elementIndex] = step.readsCopy;
            anyReads = anyReads || step.readsCopy;
        }
    }

    const bool useProgrammableBlend = anyReads &&
        device_.capabilities().supportsRasterizationOrderColorAttachmentAccess &&
        (targetImage->usage() & VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT) != 0;

    struct ElementDraw {
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
        bool reads = false;
        std::array<uint32_t, 2> counts{};
        std::array<BufferAllocation, 2> vertices;
        std::array<BufferAllocation, 2> uniforms;
    };

    std::vector<ElementDraw> draws;
    draws.reserve(draw.elements.size());
    for (size_t index = 0; index < draw.elements.size(); ++index) {
        const rendering::SDFElementDraw &element = draw.elements[index];
        ElementDraw item;
        const bool readsDest = elementReads[index];
        ElementFragment kind = ElementFragment::write;
        if (useProgrammableBlend) {
            kind = !readsDest
                ? ElementFragment::writeInput
                : (element.blendMode == rendering::SDFElementBlend::Subtraction
                       ? ElementFragment::subtractionInput
                       : ElementFragment::unionInput);
        } else {
            kind = !readsDest
                ? ElementFragment::write
                : (element.blendMode == rendering::SDFElementBlend::Subtraction
                       ? ElementFragment::subtractionTexture
                       : ElementFragment::unionTexture);
        }
        item.pipeline = elementPipeline(kind);
        item.reads = readsDest;
        item.pipelineLayout = !item.reads
            ? writePipelineLayout_
            : (useProgrammableBlend ? inputPipelineLayout_ : readPipelineLayout_);
        if (item.pipeline == VK_NULL_HANDLE) {
            failure = "an SDF element pipeline is missing";
            return false;
        }
        for (size_t box = 0; box < 2; ++box) {
            const auto &vertices = box ? element.boxVertices : element.vertices;
            if (vertices.empty()) {
                continue;
            }
            const SDFElementData uniforms = sdfElementData(element, box != 0);
            item.vertices[box] = upload(context, vertices.data(), vertices.size() * sizeof(rendering::SDFElementVertex));
            item.uniforms[box] = upload(context, &uniforms, sizeof(uniforms));
            if (!item.vertices[box] || !item.uniforms[box]) {
                failure = "upload memory is exhausted";
                return false;
            }
            item.counts[box] = static_cast<uint32_t>(vertices.size());
        }
        draws.push_back(std::move(item));
    }

    const VkSampler nearestSampler = device_.sampler(
        VK_FILTER_NEAREST,
        VK_FILTER_NEAREST,
        VK_SAMPLER_MIPMAP_MODE_NEAREST,
        true
    );
    FrameEncoder &encoder = context.encoder;
    const auto openPass = [&](rendering::LoadAction load) {
        return encoder.beginDraw({target, load, rendering::StoreAction::store, {0, 0, 0, 0}});
    };
    const auto encodeElement = [&](size_t operation, ElementDraw &item, const SurfaceRef &copy) -> bool {
        for (size_t box = 0; box < 2; ++box) {
            if (item.counts[box] == 0) {
                continue;
            }
            std::vector<DescriptorBinding> bindings = {
                DescriptorBinding::storageBuffer(0, item.vertices[box]),
                DescriptorBinding::storageBuffer(1, item.uniforms[box]),
            };
            const void *copyRoot = nullptr;
            VkDescriptorSetLayout setLayout = writeLayout_;
            if (item.reads) {
                if (useProgrammableBlend) {
                    setLayout = inputLayout_;
                    bindings.push_back(DescriptorBinding::inputAttachment(2, targetImage->mipView(0)));
                } else {
                    Image *copyImg = image(copy);
                    if (!copyImg) {
                        return false;
                    }
                    copyRoot = copyImg->root();
                    setLayout = readLayout_;
                    bindings.push_back(DescriptorBinding::combinedImageSampler(2, copyImg->view(), nearestSampler));
                }
            }
            VkDescriptorSet set = context.descriptors.allocate(setLayout, bindings);
            if (set == VK_NULL_HANDLE) {
                return false;
            }
            const VkPipeline pipeline = item.pipeline;
            const VkPipelineLayout pipelineLayout = item.pipelineLayout;
            const uint32_t count = item.counts[box];
            encoder.addDraw(
                operation,
                useProgrammableBlend ? std::initializer_list<SurfaceRef>{} : std::initializer_list<SurfaceRef>{copy},
                [pipeline, pipelineLayout, set, count, scissorWidth, scissorHeight, copyRoot](
                    VkCommandBuffer cmd,
                    const DrawTarget &,
                    AuditRecord *audit
                ) {
                    if (audit && copyRoot) {
                        audit->reads.push_back(copyRoot);
                    }
                    VkRect2D scissor{{0, 0}, {scissorWidth, scissorHeight}};
                    vkCmdSetScissor(cmd, 0, 1, &scissor);
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                    vkCmdBindDescriptorSets(
                        cmd,
                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                        pipelineLayout,
                        0,
                        1,
                        &set,
                        0,
                        nullptr
                    );
                    vkCmdDraw(cmd, count, 1, 0, 0);
                }
            );
        }
        return true;
    };

    if (useProgrammableBlend) {
        const size_t operation = openPass(rendering::LoadAction::clear);
        encoder.markUsesProgrammableBlend(operation);
        if (scissorWidth > 0 && scissorHeight > 0) {
            for (const rendering::SDFFieldPassBatch &batch : batches) {
                for (const rendering::SDFFieldElementStep &step : batch.steps) {
                    ElementDraw &item = draws[step.elementIndex];
                    if (!encodeElement(operation, item, nullptr)) {
                        encoder.endDraw(operation);
                        failure = "descriptor allocation failed";
                        return false;
                    }
                }
            }
        }
        encoder.endDraw(operation);
        return true;
    }

    SurfaceRef copy;
    for (size_t batchIndex = 0; batchIndex < batches.size(); ++batchIndex) {
        const rendering::SDFFieldPassBatch &batch = batches[batchIndex];
        if (batchIndex > 0 && batch.needsCopy && scissorWidth > 0 && scissorHeight > 0 && !batch.copyRects.empty()) {
            if (!copy) {
                copy = context.acquire(
                    scissorWidth,
                    scissorHeight,
                    VK_FORMAT_R16G16B16A16_SFLOAT,
                    TextureUsage::ShaderRead
                );
                if (!copy) {
                    failure = "the field's copy could not be allocated";
                    return false;
                }
            }
            std::vector<rendering::BlitStep> blitSteps;
            blitSteps.reserve(batch.copyRects.size());
            for (const rendering::PixelBounds &rect : batch.copyRects) {
                blitSteps.push_back(rendering::BlitStep::copy(
                    target,
                    static_cast<uint32_t>(rect.x),
                    static_cast<uint32_t>(rect.y),
                    static_cast<uint32_t>(rect.width),
                    static_cast<uint32_t>(rect.height),
                    copy,
                    static_cast<uint32_t>(rect.x),
                    static_cast<uint32_t>(rect.y)
                ));
            }
            encoder.appendBlit(std::move(blitSteps));
        }
        const size_t operation = openPass(batchIndex == 0 ? rendering::LoadAction::clear : rendering::LoadAction::load);
        if (scissorWidth > 0 && scissorHeight > 0) {
            for (const rendering::SDFFieldElementStep &step : batch.steps) {
                ElementDraw &item = draws[step.elementIndex];
                if (!encodeElement(operation, item, item.reads ? copy : nullptr)) {
                    encoder.endDraw(operation);
                    if (copy) {
                        context.release(copy);
                    }
                    failure = "descriptor allocation failed";
                    return false;
                }
            }
        }
        encoder.endDraw(operation);
    }
    if (copy) {
        context.release(copy);
    }
    return true;
}

SurfaceRef SDFFieldPipelines::drawEffect(
    BlurContext &context,
    const rendering::SDFEffectDraws &draws,
    const rendering::RenderContent &field,
    const std::array<uint32_t, 4> &scissor,
    size_t width,
    size_t height,
    VkImageView placeholder,
    std::string &failure
) {
    const VkFormat format = imageFormat(draws.format, device_.capabilities());
    if (format == VK_FORMAT_UNDEFINED || width == 0 || height == 0) {
        failure = "the effect's format or size is invalid";
        return nullptr;
    }
    Image *fieldImage = image(field.surface);
    const VkImageView fieldView = fieldImage ? fieldImage->view() : placeholder;
    if (fieldView == VK_NULL_HANDLE) {
        failure = "the field placeholder view is missing";
        return nullptr;
    }
    const void *fieldRoot = fieldImage ? fieldImage->root() : nullptr;
    const VkSampler nearestSampler = device_.sampler(
        VK_FILTER_NEAREST,
        VK_FILTER_NEAREST,
        VK_SAMPLER_MIPMAP_MODE_NEAREST,
        true
    );

    struct EffectDraw {
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };

    std::vector<EffectDraw> encoded;
    for (const SDFEffectOperationData &operation : sdfEffectOperations(draws)) {
        EffectDraw item;
        item.pipeline = effectPipeline(operation.kind, format, draws.blends);
        if (item.pipeline == VK_NULL_HANDLE) {
            failure = "an SDF effect pipeline is missing";
            return nullptr;
        }
        const BufferAllocation uniforms = upload(context, operation.uniforms.data(), operation.uniforms.size());
        if (!uniforms) {
            failure = "upload memory is exhausted";
            return nullptr;
        }
        item.set = context.descriptors.allocate(
            effectLayout_,
            {
                DescriptorBinding::combinedImageSampler(0, fieldView, nearestSampler),
                DescriptorBinding::storageBuffer(1, uniforms),
            }
        );
        if (item.set == VK_NULL_HANDLE) {
            failure = "descriptor allocation failed";
            return nullptr;
        }
        encoded.push_back(std::move(item));
    }

    const SurfaceRef output = context.acquire(
        width,
        height,
        format,
        TextureUsage::RenderTarget | TextureUsage::ShaderRead
    );
    if (!output) {
        failure = "the effect's surface could not be allocated";
        return nullptr;
    }

    const uint32_t x = std::min<uint32_t>(scissor[0], static_cast<uint32_t>(width));
    const uint32_t y = std::min<uint32_t>(scissor[1], static_cast<uint32_t>(height));
    const uint32_t w = std::min<uint32_t>(scissor[2], static_cast<uint32_t>(width) - x);
    const uint32_t h = std::min<uint32_t>(scissor[3], static_cast<uint32_t>(height) - y);
    const VkPipelineLayout pipelineLayout = effectPipelineLayout_;
    const size_t operation = context.encoder.beginDraw({
        output,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {0, 0, 0, 0},
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        true,
    });
    if (w > 0 && h > 0) {
        for (const EffectDraw &item : encoded) {
            context.encoder.addDraw(
                operation,
                {field.surface},
                [item, pipelineLayout, x, y, w, h, fieldRoot](
                    VkCommandBuffer cmd,
                    const DrawTarget &,
                    AuditRecord *audit
                ) {
                    if (audit && fieldRoot) {
                        audit->reads.push_back(fieldRoot);
                    }
                    VkRect2D rect{{static_cast<int32_t>(x), static_cast<int32_t>(y)}, {w, h}};
                    vkCmdSetScissor(cmd, 0, 1, &rect);
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, item.pipeline);
                    vkCmdBindDescriptorSets(
                        cmd,
                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                        pipelineLayout,
                        0,
                        1,
                        &item.set,
                        0,
                        nullptr
                    );
                    vkCmdDraw(cmd, 4, 1, 0, 0);
                }
            );
        }
    }
    context.encoder.endDraw(operation);
    return output;
}

} // namespace ipr::vulkan
