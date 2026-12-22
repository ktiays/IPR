//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/CornerMask.h"
#include "Vulkan/Image.h"
#include <algorithm>
#include <cstring>

namespace ipr::vulkan {

static_assert(sizeof(rendering::CornerMaskVertex) == 24, "CornerMaskVertex vertex layout");

namespace {

const uint32_t kCornerMaskSaveVertSpv[] =
    #include "Shaders/CornerMaskSave.vert.inc"
    ;

const uint32_t kCornerMaskSaveFragSpv[] =
    #include "Shaders/CornerMaskSave.frag.inc"
    ;

const uint32_t kCornerMaskVertSpv[] =
    #include "Shaders/CornerMask.vert.inc"
    ;

const uint32_t kCornerMaskMultiplyFragSpv[] =
    #include "Shaders/CornerMaskMultiply.frag.inc"
    ;

const uint32_t kCornerMaskAddFragSpv[] =
    #include "Shaders/CornerMaskAdd.frag.inc"
    ;

const uint32_t kCornerMaskCopyFragSpv[] =
    #include "Shaders/CornerMaskCopy.frag.inc"
    ;

const uint32_t kCornerMaskAttachmentFragSpv[] =
    #include "Shaders/CornerMaskAttachment.frag.inc"
    ;

const uint32_t kCornerMaskTextureFragSpv[] =
    #include "Shaders/CornerMaskTexture.frag.inc"
    ;

bool createBindingsLayout(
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

CornerMaskPipelines::CornerMaskPipelines(Device &device, FrameEncoder &encoder)
    : device_(device),
      encoder_(encoder),
      saveVert_(device.device()),
      saveFrag_(device.device()),
      restoreVert_(device.device()),
      multiplyFrag_(device.device()),
      addFrag_(device.device()),
      copyFrag_(device.device()),
      attachmentRestoreFrag_(device.device()),
      textureRestoreFrag_(device.device()) {}

CornerMaskPipelines::~CornerMaskPipelines() {
    VkDevice vkDevice = device_.device();
    for (auto &[_, handle] : pipelines_) {
        if (handle != VK_NULL_HANDLE) {
            vkDestroyPipeline(vkDevice, handle, nullptr);
        }
    }
    for (VkPipelineLayout layout : {
             textureRestorePipelineLayout_,
             attachmentRestorePipelineLayout_,
             copyPipelineLayout_,
             restorePipelineLayout_,
             savePipelineLayout_,
         }) {
        if (layout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(vkDevice, layout, nullptr);
        }
    }
    for (VkDescriptorSetLayout layout : {
             textureRestoreLayout_,
             attachmentRestoreLayout_,
             copyLayout_,
             restoreLayout_,
             saveLayout_,
         }) {
        if (layout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(vkDevice, layout, nullptr);
        }
    }
}

bool CornerMaskPipelines::ensureInitialized() {
    if (initialized_) {
        return savePipelineLayout_ != VK_NULL_HANDLE &&
            restorePipelineLayout_ != VK_NULL_HANDLE &&
            copyPipelineLayout_ != VK_NULL_HANDLE &&
            attachmentRestorePipelineLayout_ != VK_NULL_HANDLE &&
            textureRestorePipelineLayout_ != VK_NULL_HANDLE;
    }
    initialized_ = true;

    if (saveVert_.create(kCornerMaskSaveVertSpv) != VK_SUCCESS ||
        saveFrag_.create(kCornerMaskSaveFragSpv) != VK_SUCCESS ||
        restoreVert_.create(kCornerMaskVertSpv) != VK_SUCCESS ||
        multiplyFrag_.create(kCornerMaskMultiplyFragSpv) != VK_SUCCESS ||
        addFrag_.create(kCornerMaskAddFragSpv) != VK_SUCCESS ||
        copyFrag_.create(kCornerMaskCopyFragSpv) != VK_SUCCESS ||
        attachmentRestoreFrag_.create(kCornerMaskAttachmentFragSpv) != VK_SUCCESS ||
        textureRestoreFrag_.create(kCornerMaskTextureFragSpv) != VK_SUCCESS) {
        return false;
    }

    VkDevice vkDevice = device_.device();
    const VkShaderStageFlags bothStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    const VkDescriptorSetLayoutBinding samplerAndStorage[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, bothStages, nullptr},
    };
    const VkDescriptorSetLayoutBinding copyBindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
    };
    const VkDescriptorSetLayoutBinding attachmentBindings[3] = {
        {0, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, bothStages, nullptr},
        {2, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    const VkDescriptorSetLayoutBinding textureBindings[3] = {
        {0, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, bothStages, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    return createBindingsLayout(vkDevice, samplerAndStorage, saveLayout_, savePipelineLayout_) &&
        createBindingsLayout(vkDevice, samplerAndStorage, restoreLayout_, restorePipelineLayout_) &&
        createBindingsLayout(vkDevice, copyBindings, copyLayout_, copyPipelineLayout_) &&
        createBindingsLayout(vkDevice, attachmentBindings, attachmentRestoreLayout_, attachmentRestorePipelineLayout_) &&
        createBindingsLayout(vkDevice, textureBindings, textureRestoreLayout_, textureRestorePipelineLayout_);
}

VkPipeline CornerMaskPipelines::pipeline(Kind kind, VkFormat format, RenderPassMode passMode) {
    const bool save = kind == Kind::save;
    const bool blends = kind == Kind::multiply || kind == Kind::add;
    if (format == VK_FORMAT_UNDEFINED ||
        !ensureInitialized() ||
        !device_.capabilities().supportsFormat(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, blends)) {
        return VK_NULL_HANDLE;
    }
    if (kind == Kind::copy || kind == Kind::attachmentRestore) {
        passMode = RenderPassMode::cornerMaskAttachment;
    } else if (kind == Kind::textureRestore && passMode == RenderPassMode::standard) {
        passMode = RenderPassMode::programmableBlend;
    }

    const uint64_t key = (static_cast<uint64_t>(passMode) << 48) |
        (static_cast<uint64_t>(format) << 8) |
        static_cast<uint64_t>(kind);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second;
    }

    VkRenderPass renderPass = encoder_.compatibleRenderPass(format, passMode);
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    VkShaderModule fragModule = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    switch (kind) {
        case Kind::save:
            fragModule = saveFrag_.handle();
            pipelineLayout = savePipelineLayout_;
            break;
        case Kind::multiply:
            fragModule = multiplyFrag_.handle();
            pipelineLayout = restorePipelineLayout_;
            break;
        case Kind::add:
            fragModule = addFrag_.handle();
            pipelineLayout = restorePipelineLayout_;
            break;
        case Kind::copy:
            fragModule = copyFrag_.handle();
            pipelineLayout = copyPipelineLayout_;
            break;
        case Kind::attachmentRestore:
            fragModule = attachmentRestoreFrag_.handle();
            pipelineLayout = attachmentRestorePipelineLayout_;
            break;
        case Kind::textureRestore:
            fragModule = textureRestoreFrag_.handle();
            pipelineLayout = textureRestorePipelineLayout_;
            break;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = save ? saveVert_.handle() : restoreVert_.handle();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragModule;
    stages[1].pName = "main";

    VkVertexInputBindingDescription vertexBinding{};
    vertexBinding.binding = 0;
    vertexBinding.stride = sizeof(rendering::CornerMaskVertex);
    vertexBinding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription attributes[3]{};
    for (uint32_t index = 0; index < 3; ++index) {
        attributes[index].location = index;
        attributes[index].binding = 0;
        attributes[index].format = VK_FORMAT_R32G32_SFLOAT;
        attributes[index].offset = index * 8;
    }

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    if (!save) {
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &vertexBinding;
        vertexInput.vertexAttributeDescriptionCount = 3;
        vertexInput.pVertexAttributeDescriptions = attributes;
    }

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = save ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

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

    constexpr VkColorComponentFlags kAllRGBA =
        VK_COLOR_COMPONENT_R_BIT |
        VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT |
        VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendAttachmentState colorAttachments[2]{};
    if (kind == Kind::copy) {
        colorAttachments[0].blendEnable = VK_FALSE;
        colorAttachments[0].colorWriteMask = 0;
        colorAttachments[1].blendEnable = VK_FALSE;
        colorAttachments[1].colorWriteMask = kAllRGBA;
    } else {
        colorAttachments[0].colorWriteMask = kAllRGBA;
        if (kind == Kind::multiply) {
            colorAttachments[0].blendEnable = VK_TRUE;
            colorAttachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
            colorAttachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            colorAttachments[0].colorBlendOp = VK_BLEND_OP_ADD;
            colorAttachments[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            colorAttachments[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            colorAttachments[0].alphaBlendOp = VK_BLEND_OP_ADD;
        } else if (kind == Kind::add) {
            colorAttachments[0].blendEnable = VK_TRUE;
            colorAttachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            colorAttachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            colorAttachments[0].colorBlendOp = VK_BLEND_OP_ADD;
            colorAttachments[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            colorAttachments[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            colorAttachments[0].alphaBlendOp = VK_BLEND_OP_ADD;
        } else {
            colorAttachments[0].blendEnable = VK_FALSE;
        }
        colorAttachments[1].blendEnable = VK_FALSE;
        colorAttachments[1].colorWriteMask = 0;
    }

    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    if (passMode != RenderPassMode::standard) {
        #if defined( VK_EXT_rasterization_order_attachment_access )
        colorBlend.flags = VK_PIPELINE_COLOR_BLEND_STATE_CREATE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_BIT_EXT;
        #endif
    }
    colorBlend.attachmentCount = passMode == RenderPassMode::cornerMaskAttachment ? 2u : 1u;
    colorBlend.pAttachments = colorAttachments;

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
    pipelineInfo.layout = pipelineLayout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    pipelines_.emplace(key, created);
    return created;
}

bool CornerMaskPipelines::hasPipelines(VkFormat format) {
    return pipeline(Kind::save, format) != VK_NULL_HANDLE &&
        pipeline(Kind::multiply, format) != VK_NULL_HANDLE &&
        pipeline(Kind::add, format) != VK_NULL_HANDLE;
}

bool CornerMaskPipelines::hasAliasedPipelines(VkFormat format) {
    return device_.capabilities().supportsRasterizationOrderColorAttachmentAccess &&
        pipeline(Kind::copy, format, RenderPassMode::cornerMaskAttachment) != VK_NULL_HANDLE &&
        pipeline(Kind::attachmentRestore, format, RenderPassMode::cornerMaskAttachment) != VK_NULL_HANDLE;
}

bool CornerMaskPipelines::hasPackedPipelines(VkFormat format, rendering::CornerMaskRestore restore) {
    if (restore == rendering::CornerMaskRestore::texture) {
        return device_.capabilities().supportsRasterizationOrderColorAttachmentAccess &&
            pipeline(Kind::save, format) != VK_NULL_HANDLE &&
            pipeline(Kind::textureRestore, format, RenderPassMode::programmableBlend) != VK_NULL_HANDLE;
    }
    return hasPipelines(format);
}

bool CornerMaskPipelines::recordSave(
    FrameEncoder &encoder,
    DescriptorArena &descriptors,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    const rendering::SurfaceRef &destination,
    const rendering::SurfaceRef &saved,
    const std::vector<rendering::CornerMaskSave> &saves
) {
    Image *source = image(destination);
    const Image *output = image(saved);
    VkPipeline savePipeline = output ? pipeline(Kind::save, output->format()) : VK_NULL_HANDLE;
    if (!source || savePipeline == VK_NULL_HANDLE) {
        return false;
    }

    struct SavedRegionData {
        std::array<float, 4> clipRect{};
        std::array<int32_t, 2> offset{};
        std::array<int32_t, 2> padding{};
    };
    static_assert(sizeof(SavedRegionData) == 32, "std430 layout of SavedRegion");

    const uint32_t targetWidth = output->width();
    const uint32_t targetHeight = output->height();
    std::vector<SavedRegionData> regions;
    regions.reserve(saves.size());
    for (const rendering::CornerMaskSave &entry : saves) {
        const uint32_t x = std::min(entry.atlas[0], targetWidth);
        const uint32_t y = std::min(entry.atlas[1], targetHeight);
        const uint32_t width = std::min(entry.atlas[2], targetWidth - x);
        const uint32_t height = std::min(entry.atlas[3], targetHeight - y);
        if (width == 0 || height == 0) {
            continue;
        }
        const float left = 2.0f * static_cast<float>(x) / static_cast<float>(targetWidth) - 1.0f;
        const float right = 2.0f * static_cast<float>(x + width) / static_cast<float>(targetWidth) - 1.0f;
        const float top = 2.0f * static_cast<float>(y) / static_cast<float>(targetHeight) - 1.0f;
        const float bottom = 2.0f * static_cast<float>(y + height) / static_cast<float>(targetHeight) - 1.0f;
        regions.push_back({{left, top, right, bottom}, entry.offset, {0, 0}});
    }
    const uint32_t instanceCount = static_cast<uint32_t>(regions.size());
    if (regions.empty()) {
        regions.push_back({});
    }

    const BufferAllocation regionData = uploads.allocate(
        regions.data(),
        regions.size() * sizeof(regions[0]),
        storageOffsetAlignment
    );
    if (!regionData) {
        return false;
    }

    const VkSampler nearest = device_.sampler(
        VK_FILTER_NEAREST,
        VK_FILTER_NEAREST,
        VK_SAMPLER_MIPMAP_MODE_NEAREST,
        true
    );
    const VkDescriptorSet set = descriptors.allocate(saveLayout_, {
        DescriptorBinding::combinedImageSampler(0, source->mipView(0), nearest),
        DescriptorBinding::storageBuffer(1, regionData),
    });
    if (set == VK_NULL_HANDLE) {
        return false;
    }

    VkPipelineLayout pipeLayout = savePipelineLayout_;
    const void *sourceRoot = source->root();
    const size_t operation = encoder.beginDraw({
        saved,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {},
    });
    encoder.addDraw(operation, {destination}, [savePipeline, pipeLayout, set, instanceCount, sourceRoot](
        VkCommandBuffer cmd,
        const DrawTarget &,
        AuditRecord *audit
    ) {
        if (instanceCount == 0) {
            return;
        }
        if (audit) {
            audit->reads.push_back(sourceRoot);
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, savePipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &set, 0, nullptr);
        vkCmdDraw(cmd, 4, instanceCount, 0, 0);
    });
    encoder.endDraw(operation);
    return true;
}

bool CornerMaskPipelines::recordCopy(
    FrameEncoder &encoder,
    size_t operation,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    const rendering::CornerMaskDraw &draw,
    VkFormat format
) {
    VkPipeline copyPipe = pipeline(Kind::copy, format, RenderPassMode::cornerMaskAttachment);
    if (copyPipe == VK_NULL_HANDLE ||
        !draw.indices ||
        draw.vertices.empty() ||
        draw.indices->indices.empty()) {
        return false;
    }

    CornerMaskParameters parameters;
    parameters.projection = draw.projection;
    parameters.blend = draw.blend;
    parameters.continuous = draw.continuous ? 1u : 0u;
    parameters.clampsCoordinates = draw.clampsCoordinates ? 1u : 0u;

    const auto &indices = draw.indices->indices;
    const BufferAllocation parameterData = uploads.allocate(&parameters, sizeof(parameters), storageOffsetAlignment);
    const BufferAllocation vertexData = uploads.allocate(
        draw.vertices.data(),
        draw.vertices.size() * sizeof(rendering::CornerMaskVertex),
        4
    );
    const size_t paddedIndexBytes = (indices.size() * sizeof(uint16_t) + 3) & ~size_t{3};
    const BufferAllocation indexData = uploads.allocate(paddedIndexBytes, 4);
    if (!parameterData || !vertexData || !indexData) {
        return false;
    }
    std::memset(indexData.mapped, 0, paddedIndexBytes);
    std::memcpy(indexData.mapped, indices.data(), indices.size() * sizeof(uint16_t));

    encoder.markUsesCornerMaskAttachment(operation);
    const uint32_t indexCount = static_cast<uint32_t>(indices.size());
    VkDescriptorSetLayout layout = copyLayout_;
    VkPipelineLayout pipeLayout = copyPipelineLayout_;
    DescriptorArena *descriptors = &encoder.descriptors();
    encoder.addDraw(
        operation,
        {},
        [copyPipe, layout, pipeLayout, descriptors, parameterData, vertexData, indexData, indexCount](
            VkCommandBuffer cmd,
            const DrawTarget &target,
            AuditRecord *
        ) {
            if (target.colorInputView == VK_NULL_HANDLE) {
                return;
            }
            const VkDescriptorSet set = descriptors->allocate(layout, {
                DescriptorBinding::inputAttachment(0, target.colorInputView),
                DescriptorBinding::storageBuffer(1, parameterData),
            });
            if (set == VK_NULL_HANDLE) {
                return;
            }
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, copyPipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &set, 0, nullptr);
            const VkDeviceSize vbOffset = vertexData.offset;
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertexData.buffer, &vbOffset);
            vkCmdBindIndexBuffer(cmd, indexData.buffer, indexData.offset, VK_INDEX_TYPE_UINT16);
            vkCmdDrawIndexed(cmd, indexCount, 1, 0, 0, 0);
        }
    );
    return true;
}

bool CornerMaskPipelines::recordRestore(
    FrameEncoder &encoder,
    size_t operation,
    DescriptorArena &descriptors,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    const rendering::CornerMaskDraw &draw,
    const rendering::SurfaceRef &saved,
    VkFormat format
) {
    if (!draw.indices || draw.vertices.empty() || draw.indices->indices.empty()) {
        return false;
    }

    CornerMaskParameters parameters;
    parameters.projection = draw.projection;
    parameters.blend = draw.blend;
    parameters.continuous = draw.continuous ? 1u : 0u;
    parameters.clampsCoordinates = draw.clampsCoordinates ? 1u : 0u;

    const auto &indices = draw.indices->indices;
    const BufferAllocation parameterData = uploads.allocate(&parameters, sizeof(parameters), storageOffsetAlignment);
    const BufferAllocation vertexData = uploads.allocate(
        draw.vertices.data(),
        draw.vertices.size() * sizeof(rendering::CornerMaskVertex),
        4
    );
    const size_t paddedIndexBytes = (indices.size() * sizeof(uint16_t) + 3) & ~size_t{3};
    const BufferAllocation indexData = uploads.allocate(paddedIndexBytes, 4);
    if (!parameterData || !vertexData || !indexData) {
        return false;
    }
    std::memset(indexData.mapped, 0, paddedIndexBytes);
    std::memcpy(indexData.mapped, indices.data(), indices.size() * sizeof(uint16_t));
    const uint32_t indexCount = static_cast<uint32_t>(indices.size());

    if (draw.restore == rendering::CornerMaskRestore::attachment) {
        VkPipeline restorePipe = pipeline(Kind::attachmentRestore, format, RenderPassMode::cornerMaskAttachment);
        if (restorePipe == VK_NULL_HANDLE) {
            return false;
        }
        encoder.markUsesCornerMaskAttachment(operation);
        VkDescriptorSetLayout layout = attachmentRestoreLayout_;
        VkPipelineLayout pipeLayout = attachmentRestorePipelineLayout_;
        DescriptorArena *arena = &descriptors;
        encoder.addDraw(
            operation,
            {},
            [restorePipe, layout, pipeLayout, arena, parameterData, vertexData, indexData, indexCount](
                VkCommandBuffer cmd,
                const DrawTarget &target,
                AuditRecord *
            ) {
                if (target.colorInputView == VK_NULL_HANDLE || target.auxiliaryInputView == VK_NULL_HANDLE) {
                    return;
                }
                const VkDescriptorSet set = arena->allocate(layout, {
                    DescriptorBinding::inputAttachment(0, target.colorInputView),
                    DescriptorBinding::storageBuffer(1, parameterData),
                    DescriptorBinding::inputAttachment(2, target.auxiliaryInputView),
                });
                if (set == VK_NULL_HANDLE) {
                    return;
                }
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, restorePipe);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &set, 0, nullptr);
                const VkDeviceSize vbOffset = vertexData.offset;
                vkCmdBindVertexBuffers(cmd, 0, 1, &vertexData.buffer, &vbOffset);
                vkCmdBindIndexBuffer(cmd, indexData.buffer, indexData.offset, VK_INDEX_TYPE_UINT16);
                vkCmdDrawIndexed(cmd, indexCount, 1, 0, 0, 0);
            }
        );
        return true;
    }

    Image *savedImage = image(saved);
    if (!savedImage) {
        return false;
    }
    const VkSampler nearest = device_.sampler(
        VK_FILTER_NEAREST,
        VK_FILTER_NEAREST,
        VK_SAMPLER_MIPMAP_MODE_NEAREST,
        true
    );
    const auto scissor = draw.scissor;
    const auto restored = draw.restoredScissor;
    const void *savedRoot = savedImage->root();

    if (draw.restore == rendering::CornerMaskRestore::texture) {
        if (pipeline(Kind::textureRestore, format, RenderPassMode::programmableBlend) == VK_NULL_HANDLE) {
            return false;
        }
        encoder.markUsesProgrammableBlend(operation);
        VkDescriptorSetLayout layout = textureRestoreLayout_;
        VkPipelineLayout pipeLayout = textureRestorePipelineLayout_;
        VkImageView savedView = savedImage->mipView(0);
        DescriptorArena *arena = &descriptors;
        encoder.addDraw(
            operation,
            {saved},
            [this,
             layout,
             pipeLayout,
             arena,
             parameterData,
             savedView,
             nearest,
             vertexData,
             indexData,
             indexCount,
             scissor,
             restored,
             savedRoot](VkCommandBuffer cmd, const DrawTarget &target, AuditRecord *audit) {
                if (audit) {
                    audit->reads.push_back(savedRoot);
                }
                if (target.colorInputView == VK_NULL_HANDLE) {
                    return;
                }
                VkPipeline state = pipeline(Kind::textureRestore, target.format, target.passMode);
                if (state == VK_NULL_HANDLE) {
                    return;
                }
                const uint32_t targetWidth = target.image ? target.image->width() : target.width;
                const uint32_t targetHeight = target.image ? target.image->height() : target.height;
                const auto clamped = [&](const std::array<uint32_t, 4> &rect) {
                    const uint32_t x = std::min(rect[0], targetWidth);
                    const uint32_t y = std::min(rect[1], targetHeight);
                    return std::array<uint32_t, 4>{
                        x,
                        y,
                        std::min(rect[2], targetWidth - x),
                        std::min(rect[3], targetHeight - y),
                    };
                };
                const auto clip = clamped(scissor);
                if (clip[2] == 0 || clip[3] == 0) {
                    return;
                }
                const VkDescriptorSet set = arena->allocate(layout, {
                    DescriptorBinding::inputAttachment(0, target.colorInputView),
                    DescriptorBinding::storageBuffer(1, parameterData),
                    DescriptorBinding::combinedImageSampler(2, savedView, nearest),
                });
                if (set == VK_NULL_HANDLE) {
                    return;
                }
                VkRect2D clipRect{};
                clipRect.offset = {static_cast<int32_t>(clip[0]), static_cast<int32_t>(clip[1])};
                clipRect.extent = {clip[2], clip[3]};
                vkCmdSetScissor(cmd, 0, 1, &clipRect);
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, state);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &set, 0, nullptr);
                const VkDeviceSize vbOffset = vertexData.offset;
                vkCmdBindVertexBuffers(cmd, 0, 1, &vertexData.buffer, &vbOffset);
                vkCmdBindIndexBuffer(cmd, indexData.buffer, indexData.offset, VK_INDEX_TYPE_UINT16);
                vkCmdDrawIndexed(cmd, indexCount, 1, 0, 0, 0);
                const auto whole = clamped(restored);
                VkRect2D wholeRect{};
                wholeRect.offset = {static_cast<int32_t>(whole[0]), static_cast<int32_t>(whole[1])};
                wholeRect.extent = {std::max(whole[2], 1u), std::max(whole[3], 1u)};
                vkCmdSetScissor(cmd, 0, 1, &wholeRect);
            }
        );
        return true;
    }

    VkPipeline multiply = pipeline(Kind::multiply, format);
    VkPipeline add = pipeline(Kind::add, format);
    if (multiply == VK_NULL_HANDLE || add == VK_NULL_HANDLE) {
        return false;
    }
    const VkDescriptorSet set = descriptors.allocate(restoreLayout_, {
        DescriptorBinding::combinedImageSampler(0, savedImage->mipView(0), nearest),
        DescriptorBinding::storageBuffer(1, parameterData),
    });
    if (set == VK_NULL_HANDLE) {
        return false;
    }

    VkPipelineLayout pipeLayout = restorePipelineLayout_;
    encoder.addDraw(
        operation,
        {saved},
        [this, multiply, add, pipeLayout, set, vertexData, indexData, indexCount, scissor, restored, savedRoot](
            VkCommandBuffer cmd,
            const DrawTarget &target,
            AuditRecord *audit
        ) {
            if (audit) {
                audit->reads.push_back(savedRoot);
            }
            const VkPipeline activeMultiply = target.passMode == RenderPassMode::standard
                ? multiply
                : pipeline(Kind::multiply, target.format, target.passMode);
            const VkPipeline activeAdd = target.passMode == RenderPassMode::standard
                ? add
                : pipeline(Kind::add, target.format, target.passMode);
            if (activeMultiply == VK_NULL_HANDLE || activeAdd == VK_NULL_HANDLE) {
                return;
            }
            const uint32_t targetWidth = target.image ? target.image->width() : target.width;
            const uint32_t targetHeight = target.image ? target.image->height() : target.height;
            const auto clamped = [&](const std::array<uint32_t, 4> &rect) {
                const uint32_t x = std::min(rect[0], targetWidth);
                const uint32_t y = std::min(rect[1], targetHeight);
                return std::array<uint32_t, 4>{
                    x,
                    y,
                    std::min(rect[2], targetWidth - x),
                    std::min(rect[3], targetHeight - y),
                };
            };
            const auto clip = clamped(scissor);
            if (clip[2] == 0 || clip[3] == 0) {
                return;
            }
            VkRect2D clipRect{};
            clipRect.offset = {static_cast<int32_t>(clip[0]), static_cast<int32_t>(clip[1])};
            clipRect.extent = {clip[2], clip[3]};
            vkCmdSetScissor(cmd, 0, 1, &clipRect);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &set, 0, nullptr);
            const VkDeviceSize vbOffset = vertexData.offset;
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertexData.buffer, &vbOffset);
            vkCmdBindIndexBuffer(cmd, indexData.buffer, indexData.offset, VK_INDEX_TYPE_UINT16);
            for (VkPipeline state : {activeMultiply, activeAdd}) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, state);
                vkCmdDrawIndexed(cmd, indexCount, 1, 0, 0, 0);
            }
            const auto whole = clamped(restored);
            VkRect2D wholeRect{};
            wholeRect.offset = {static_cast<int32_t>(whole[0]), static_cast<int32_t>(whole[1])};
            wholeRect.extent = {std::max(whole[2], 1u), std::max(whole[3], 1u)};
            vkCmdSetScissor(cmd, 0, 1, &wholeRect);
        }
    );
    return true;
}

} // namespace ipr::vulkan
