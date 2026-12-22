//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Projection.h"
#include "Vulkan/Image.h"
#include <cstring>
#include <vector>

namespace ipr::vulkan {

namespace {

const uint32_t kProjectionVertSpv[] =
    #include "Shaders/Projection.vert.inc"
    ;

const uint32_t kProjectionFragSpv[] =
    #include "Shaders/Projection.frag.inc"
    ;

} // namespace

ProjectionPipelines::ProjectionPipelines(Device &device, FrameEncoder &encoder)
    : device_(device),
      encoder_(encoder),
      vertex_(device.device()),
      fragment_(device.device()) {}

ProjectionPipelines::~ProjectionPipelines() {
    VkDevice vkDevice = device_.device();
    for (auto &[_, handle] : pipelines_) {
        if (handle != VK_NULL_HANDLE) {
            vkDestroyPipeline(vkDevice, handle, nullptr);
        }
    }
    if (layout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, layout_, nullptr);
    }
    if (sourceLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, sourceLayout_, nullptr);
    }
    if (clipLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, clipLayout_, nullptr);
    }
}

bool ProjectionPipelines::ensureInitialized() {
    if (initialized_) {
        return layout_ != VK_NULL_HANDLE;
    }
    initialized_ = true;

    if (vertex_.create(kProjectionVertSpv) != VK_SUCCESS || fragment_.create(kProjectionFragSpv) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding clipBinding{};
    clipBinding.binding = 0;
    clipBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    clipBinding.descriptorCount = 1;
    clipBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo clipInfo{};
    clipInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    clipInfo.bindingCount = 1;
    clipInfo.pBindings = &clipBinding;
    if (vkCreateDescriptorSetLayout(device_.device(), &clipInfo, nullptr, &clipLayout_) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding sourceBindings[2]{};
    sourceBindings[0].binding = 0;
    sourceBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    sourceBindings[0].descriptorCount = 1;
    sourceBindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    sourceBindings[1].binding = 1;
    sourceBindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    sourceBindings[1].descriptorCount = 1;
    sourceBindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo sourceInfo{};
    sourceInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    sourceInfo.bindingCount = 2;
    sourceInfo.pBindings = sourceBindings;
    if (vkCreateDescriptorSetLayout(device_.device(), &sourceInfo, nullptr, &sourceLayout_) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayout setLayouts[2] = {clipLayout_, sourceLayout_};
    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 2;
    layoutInfo.pSetLayouts = setLayouts;
    return vkCreatePipelineLayout(device_.device(), &layoutInfo, nullptr, &layout_) == VK_SUCCESS;
}

VkPipeline ProjectionPipelines::pipeline(VkFormat format) {
    if (format == VK_FORMAT_UNDEFINED || !ensureInitialized()) {
        return VK_NULL_HANDLE;
    }
    const uint32_t key = static_cast<uint32_t>(format);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second;
    }
    VkRenderPass renderPass = encoder_.compatibleRenderPass(format);
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex_.handle();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment_.handle();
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

    VkPipelineColorBlendAttachmentState colorAttachment{};
    colorAttachment.blendEnable = VK_FALSE;
    colorAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT |
        VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT |
        VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &colorAttachment;

    const VkDynamicState dynamicStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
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
    pipelineInfo.layout = layout_;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    pipelines_.emplace(key, created);
    return created;
}

bool ProjectionPipelines::record(
    FrameEncoder &encoder,
    DescriptorArena &descriptors,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    CompositePipelines &samplers,
    const rendering::SurfaceRef &target,
    const rendering::ProjectionDraw &draw
) {
    const Image *output = image(target);
    Image *sourceImage = draw.source ? image(draw.source->surface) : nullptr;
    VkPipeline projection = output ? pipeline(output->format()) : VK_NULL_HANDLE;
    if (projection == VK_NULL_HANDLE || !sourceImage) {
        return false;
    }
    const rendering::RenderContent &source = *draw.source;
    ProjectionParameters parameters;
    parameters.roundedClipCount = static_cast<uint32_t>(source.roundedClips.size());
    parameters.inverseX = draw.inverse[0];
    parameters.inverseY = draw.inverse[1];
    parameters.inverseW = draw.inverse[2];
    parameters.sourceFrame = draw.sourceFrame;
    parameters.atlasRect = draw.atlasRect;
    parameters.sampleRect = draw.sampleRect;
    parameters.clipRect = draw.clipRect;
    parameters.drawableSize = draw.drawableSize;

    std::vector<RoundedClipData> clips;
    clips.reserve(std::max<size_t>(source.roundedClips.size(), 1));
    for (const rendering::RoundedClip &clip : source.roundedClips) {
        clips.push_back(roundedClipData(clip));
    }
    if (clips.empty()) {
        clips.emplace_back();
    }

    const BufferAllocation parameterData = uploads.allocate(&parameters, sizeof(parameters), storageOffsetAlignment);
    const BufferAllocation clipData = uploads.allocate(
        clips.data(),
        clips.size() * sizeof(RoundedClipData),
        storageOffsetAlignment
    );
    if (!parameterData || !clipData) {
        return false;
    }

    const VkDescriptorSet clipSet = descriptors.allocate(clipLayout_, {
        DescriptorBinding::storageBuffer(0, clipData),
    });
    const VkSampler sourceSampler = samplers.sampler(
        draw.minificationFilter,
        draw.magnificationFilter,
        source.mipmapped,
        sourceImage->format()
    );
    const VkDescriptorSet sourceSet = descriptors.allocate(sourceLayout_, {
        DescriptorBinding::storageBuffer(0, parameterData),
        DescriptorBinding::combinedImageSampler(1, sourceImage->view(), sourceSampler),
    });
    if (clipSet == VK_NULL_HANDLE || sourceSet == VK_NULL_HANDLE) {
        return false;
    }

    VkPipelineLayout pipeLayout = layout_;
    const void *sourceRoot = sourceImage->root();
    const size_t operation = encoder.beginDraw({
        target,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {},
    });
    encoder.addDraw(operation, {source.surface}, [projection, pipeLayout, clipSet, sourceSet, sourceRoot](
        VkCommandBuffer cmd,
        const DrawTarget &,
        AuditRecord *audit
    ) {
        if (audit) {
            audit->reads.push_back(sourceRoot);
        }
        const VkDescriptorSet sets[2] = {clipSet, sourceSet};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, projection);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 2, sets, 0, nullptr);
        vkCmdDraw(cmd, 4, 1, 0, 0);
    });
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::vulkan
