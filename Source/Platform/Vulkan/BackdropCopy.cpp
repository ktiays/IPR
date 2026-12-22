//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/BackdropCopy.h"
#include "Vulkan/Image.h"
#include <array>
#include <cstring>

namespace ipr::vulkan {

namespace {

const uint32_t kBackdropCopyVertSpv[] =
    #include "Shaders/BackdropCopy.vert.inc"
    ;

const uint32_t kBackdropCopyFragSpv[] =
    #include "Shaders/BackdropCopy.frag.inc"
    ;

struct BackdropCopyVertex {
    std::array<float, 2> position{};
    std::array<float, 2> texcoord{};
};
static_assert(sizeof(BackdropCopyVertex) == 16, "std430 layout of BackdropCopyVertex");
static_assert(sizeof(rendering::BackdropCopyVertex) == sizeof(BackdropCopyVertex), "Core vertex matches shader");

struct BackdropCopyUniforms {
    std::array<float, 2> targetSize{};
    std::array<float, 2> sourceSize{};
    std::array<std::array<float, 4>, 4> offsets{};
    std::array<float, 4> weights{};
};
static_assert(sizeof(BackdropCopyUniforms) == 96, "std430 layout of BackdropCopyUniforms");

BufferAllocation uploadAligned(UploadArena &uploads, uint32_t alignment, const void *bytes, size_t size) {
    const size_t alignedSize = (size + 15) & ~size_t{15};
    const BufferAllocation allocation = uploads.allocate(alignedSize, alignment);
    if (allocation) {
        std::memset(allocation.mapped, 0, allocation.size);
        std::memcpy(allocation.mapped, bytes, size);
    }
    return allocation;
}

} // namespace

BackdropCopyPipelines::BackdropCopyPipelines(Device &device, FrameEncoder &encoder)
    : device_(device),
      encoder_(encoder),
      vertex_(device.device()),
      fragment_(device.device()) {}

BackdropCopyPipelines::~BackdropCopyPipelines() {
    VkDevice vkDevice = device_.device();
    for (auto &[_, handle] : pipelines_) {
        if (handle != VK_NULL_HANDLE) {
            vkDestroyPipeline(vkDevice, handle, nullptr);
        }
    }
    if (pipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, pipelineLayout_, nullptr);
    }
    if (layout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, layout_, nullptr);
    }
}

bool BackdropCopyPipelines::ensureInitialized() {
    if (initialized_) {
        return pipelineLayout_ != VK_NULL_HANDLE;
    }
    initialized_ = true;

    if (vertex_.create(kBackdropCopyVertSpv) != VK_SUCCESS || fragment_.create(kBackdropCopyFragSpv) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding bindings[3]{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    bindings[2].binding = 2;
    bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[2].descriptorCount = 1;
    bindings[2].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo setInfo{};
    setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setInfo.bindingCount = 3;
    setInfo.pBindings = bindings;
    if (vkCreateDescriptorSetLayout(device_.device(), &setInfo, nullptr, &layout_) != VK_SUCCESS) {
        return false;
    }

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &layout_;
    return vkCreatePipelineLayout(device_.device(), &layoutInfo, nullptr, &pipelineLayout_) == VK_SUCCESS;
}

VkPipeline BackdropCopyPipelines::pipeline(rendering::BackdropDownsampleMode mode, VkFormat format) {
    if (format == VK_FORMAT_UNDEFINED || !ensureInitialized()) {
        return VK_NULL_HANDLE;
    }
    const uint32_t modeConstant = static_cast<uint32_t>(mode);
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(modeConstant & 0xffu);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second;
    }
    VkRenderPass renderPass = encoder_.compatibleRenderPass(format);
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    VkSpecializationMapEntry specEntry{};
    specEntry.constantID = 0;
    specEntry.offset = 0;
    specEntry.size = sizeof(uint32_t);

    VkSpecializationInfo specInfo{};
    specInfo.mapEntryCount = 1;
    specInfo.pMapEntries = &specEntry;
    specInfo.dataSize = sizeof(uint32_t);
    specInfo.pData = &modeConstant;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex_.handle();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment_.handle();
    stages[1].pName = "main";
    stages[1].pSpecializationInfo = &specInfo;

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
    pipelineInfo.layout = pipelineLayout_;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    pipelines_.emplace(key, created);
    return created;
}

bool BackdropCopyPipelines::record(
    FrameEncoder &encoder,
    DescriptorArena &descriptors,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    const rendering::BackdropCopy &copy
) {
    Image *source = image(copy.source);
    const Image *surface = image(copy.surface);
    if (copy.form != rendering::BackdropCopyForm::Render || !source || !surface) {
        return false;
    }
    VkPipeline pass = pipeline(copy.mode, surface->format());
    if (pass == VK_NULL_HANDLE) {
        return false;
    }

    VkDescriptorSet set = VK_NULL_HANDLE;
    const uint32_t vertexCount = static_cast<uint32_t>(copy.vertices.size());
    if (vertexCount > 0) {
        BackdropCopyUniforms uniforms;
        uniforms.targetSize = copy.targetSize;
        uniforms.sourceSize = copy.sourceSize;
        for (size_t index = 0; index < 4; ++index) {
            uniforms.offsets[index] = {copy.offsets[index][0], copy.offsets[index][1], 0.0f, 0.0f};
        }
        uniforms.weights = copy.weights;

        const BufferAllocation vertexData = uploadAligned(
            uploads,
            storageOffsetAlignment,
            copy.vertices.data(),
            copy.vertices.size() * sizeof(BackdropCopyVertex)
        );
        const BufferAllocation uniformData = uploadAligned(
            uploads,
            storageOffsetAlignment,
            &uniforms,
            sizeof(uniforms)
        );
        if (!vertexData || !uniformData) {
            return false;
        }

        const bool canLinear = device_.capabilities().supportsLinearFiltering(source->format());
        const VkFilter filter = (copy.filter == ContentFilter::Linear && canLinear)
            ? VK_FILTER_LINEAR
            : VK_FILTER_NEAREST;
        const VkSampler sampler = device_.sampler(filter, filter, VK_SAMPLER_MIPMAP_MODE_NEAREST, true);
        set = descriptors.allocate(layout_, {
            DescriptorBinding::combinedImageSampler(0, source->view(), sampler),
            DescriptorBinding::storageBuffer(1, vertexData),
            DescriptorBinding::storageBuffer(2, uniformData),
        });
        if (set == VK_NULL_HANDLE) {
            return false;
        }
    }

    const size_t operation = encoder.beginDraw({
        copy.surface,
        copy.updateBounds ? rendering::LoadAction::load : rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {0, 0, 0, 0},
    });
    if (set != VK_NULL_HANDLE) {
        VkPipelineLayout pipeLayout = pipelineLayout_;
        const void *sourceRoot = source->root();
        encoder.addDraw(
            operation,
            {copy.source},
            [pass, pipeLayout, set, vertexCount, sourceRoot, clip = copy.updateBounds](
                VkCommandBuffer cmd, const DrawTarget &, AuditRecord *audit
            ) {
                if (audit) {
                    audit->reads.push_back(sourceRoot);
                }
                if (clip) {
                    const VkRect2D scissor{
                        {clip->x, clip->y},
                        {static_cast<uint32_t>(clip->width), static_cast<uint32_t>(clip->height)}
                    };
                    vkCmdSetScissor(cmd, 0, 1, &scissor);
                }
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass);
                vkCmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &set, 0, nullptr
                );
                vkCmdDraw(cmd, vertexCount, 1, 0, 0);
            }
        );
    }
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::vulkan
