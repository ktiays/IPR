//
//  Created by ktiays on 2026/11/17.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/MeshDraw.h"
#include "Vulkan/Image.h"
#include <algorithm>
#include <cstring>
#include <vector>

namespace ipr::vulkan {

namespace {

const uint32_t kMeshDrawVertSpv[] =
    #include "Shaders/MeshDraw.vert.inc"
    ;

const uint32_t kMeshDrawFragSpv[] =
    #include "Shaders/MeshDraw.frag.inc"
    ;

} // namespace

MeshPipelines::MeshPipelines(Device &device, FrameEncoder &encoder)
    : device_(device),
      encoder_(encoder),
      vertex_(device.device()),
      fragment_(device.device()) {}

MeshPipelines::~MeshPipelines() {
    VkDevice vkDevice = device_.device();
    for (auto &[_, handle] : pipelines_) {
        if (handle != VK_NULL_HANDLE) {
            vkDestroyPipeline(vkDevice, handle, nullptr);
        }
    }
    if (layout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, layout_, nullptr);
    }
    if (bindingLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, bindingLayout_, nullptr);
    }
}

bool MeshPipelines::ensureInitialized() {
    if (initialized_) {
        return layout_ != VK_NULL_HANDLE;
    }
    initialized_ = true;

    if (vertex_.create(kMeshDrawVertSpv) != VK_SUCCESS || fragment_.create(kMeshDrawFragSpv) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding bindings[3]{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    bindings[2].binding = 2;
    bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[2].descriptorCount = 1;
    bindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo setInfo{};
    setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setInfo.bindingCount = 3;
    setInfo.pBindings = bindings;
    if (vkCreateDescriptorSetLayout(device_.device(), &setInfo, nullptr, &bindingLayout_) != VK_SUCCESS) {
        return false;
    }

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &bindingLayout_;
    return vkCreatePipelineLayout(device_.device(), &layoutInfo, nullptr, &layout_) == VK_SUCCESS;
}

VkPipeline MeshPipelines::pipeline(VkFormat format) {
    if (format == VK_FORMAT_UNDEFINED || !ensureInitialized()) {
        return VK_NULL_HANDLE;
    }
    if (!device_.capabilities().supportsFormat(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, true)) {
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

    VkPipelineColorBlendAttachmentState colorAttachment{};
    colorAttachment.blendEnable = VK_TRUE;
    colorAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    colorAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    colorAttachment.colorBlendOp = VK_BLEND_OP_ADD;
    colorAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    colorAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    colorAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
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

bool MeshPipelines::record(
    FrameEncoder &encoder,
    DescriptorArena &descriptors,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    CompositePipelines &samplers,
    const rendering::SurfaceRef &target,
    const rendering::MeshDraw &draw
) {
    const Image *output = image(target);
    Image *sourceImage = draw.source ? image(draw.source->surface) : nullptr;
    VkPipeline mesh = output ? pipeline(output->format()) : VK_NULL_HANDLE;
    const auto &triangles = draw.geometry.vertices;
    if (mesh == VK_NULL_HANDLE || !sourceImage || triangles.empty()) {
        return false;
    }

    MeshParameters parameters;
    for (size_t column = 0; column < 4; ++column) {
        for (size_t row = 0; row < 4; ++row) {
            parameters.matrix[column][row] = draw.geometry.matrix[4 * column + row];
        }
    }
    parameters.textureClamp = draw.textureClamp;
    for (size_t index = 0; index < draw.clipPlaneCount; ++index) {
        const auto &plane = draw.clipPlanes[index];
        parameters.clipPlanes[index] = {plane[0], plane[1], plane[2], 0.0f};
    }
    parameters.clipPlaneCount = draw.clipPlaneCount;

    std::vector<MeshVertexData> vertices(triangles.size());
    for (size_t index = 0; index < triangles.size(); ++index) {
        vertices[index].position = triangles[index].position;
        vertices[index].texcoord = triangles[index].texcoord;
    }

    const BufferAllocation parameterData = uploads.allocate(&parameters, sizeof(parameters), storageOffsetAlignment);
    const BufferAllocation vertexData = uploads.allocate(
        vertices.data(),
        vertices.size() * sizeof(MeshVertexData),
        storageOffsetAlignment
    );
    if (!parameterData || !vertexData) {
        return false;
    }

    const VkSampler sourceSampler = samplers.sampler(
        draw.minificationFilter,
        draw.magnificationFilter,
        false,
        sourceImage->format()
    );
    const VkDescriptorSet set = descriptors.allocate(bindingLayout_, {
        DescriptorBinding::storageBuffer(0, parameterData),
        DescriptorBinding::storageBuffer(1, vertexData),
        DescriptorBinding::combinedImageSampler(2, sourceImage->view(), sourceSampler),
    });
    if (set == VK_NULL_HANDLE) {
        return false;
    }

    VkPipelineLayout pipeLayout = layout_;
    const uint32_t vertexCount = static_cast<uint32_t>(vertices.size());
    const std::array<float, 2> size = draw.drawableSize;
    const std::array<uint32_t, 4> scissor = {
        static_cast<uint32_t>(draw.scissor[0]),
        static_cast<uint32_t>(draw.scissor[1]),
        static_cast<uint32_t>(draw.scissor[2] - draw.scissor[0]),
        static_cast<uint32_t>(draw.scissor[3] - draw.scissor[1]),
    };
    const void *sourceRoot = sourceImage->root();
    const size_t operation = encoder.beginDraw({
        target,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {},
    });
    encoder.addDraw(operation, {draw.source->surface}, [mesh, pipeLayout, set, vertexCount, size, scissor, sourceRoot](
        VkCommandBuffer cmd,
        const DrawTarget &drawTarget,
        AuditRecord *audit
    ) {
        if (audit) {
            audit->reads.push_back(sourceRoot);
        }
        if (!drawTarget.image) {
            return;
        }
        const uint32_t maxWidth = drawTarget.image->width();
        const uint32_t maxHeight = drawTarget.image->height();
        const uint32_t left = std::min(scissor[0], maxWidth);
        const uint32_t top = std::min(scissor[1], maxHeight);
        const uint32_t right = std::min(scissor[0] + scissor[2], maxWidth);
        const uint32_t bottom = std::min(scissor[1] + scissor[3], maxHeight);
        if (right <= left || bottom <= top || size[0] <= 0.0f || size[1] <= 0.0f) {
            return;
        }
        VkViewport viewport{0.0f, 0.0f, size[0], size[1], 0.0f, 1.0f};
        VkRect2D scissorRect{{static_cast<int32_t>(left), static_cast<int32_t>(top)}, {right - left, bottom - top}};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mesh);
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissorRect);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &set, 0, nullptr);
        vkCmdDraw(cmd, vertexCount, 1, 0, 0);
    });
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::vulkan
