//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Filters/FilterPipelines.h"
#include "Vulkan/Image.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace ipr::vulkan {

namespace {

const uint32_t kFilterVertSpv[] =
    #include "Shaders/Filter.vert.inc"
    ;

const uint32_t kFilter0FragSpv[] =
    #include "Shaders/Filter0.frag.inc"
    ;

const uint32_t kFilter1FragSpv[] =
    #include "Shaders/Filter1.frag.inc"
    ;

const uint32_t kFilter2FragSpv[] =
    #include "Shaders/Filter2.frag.inc"
    ;

const uint32_t kFilter3FragSpv[] =
    #include "Shaders/Filter3.frag.inc"
    ;

const uint32_t kFilter4FragSpv[] =
    #include "Shaders/Filter4.frag.inc"
    ;

const uint32_t kFilter5FragSpv[] =
    #include "Shaders/Filter5.frag.inc"
    ;

const uint32_t kFilter6FragSpv[] =
    #include "Shaders/Filter6.frag.inc"
    ;

const uint32_t kFilter7FragSpv[] =
    #include "Shaders/Filter7.frag.inc"
    ;

const uint32_t kFilter8FragSpv[] =
    #include "Shaders/Filter8.frag.inc"
    ;

const uint32_t kFilter9FragSpv[] =
    #include "Shaders/Filter9.frag.inc"
    ;

const uint32_t kVibrantCompositeFragSpv[] =
    #include "Shaders/VibrantComposite.frag.inc"
    ;

} // namespace

bool inputRegion(const rendering::RenderContent &content, double renderScale, InputRegionData &region) {
    const Rect &frame = content.frame;
    const Rect &atlas = content.atlasRect;
    const Rect &sample = content.sampleRect;
    const auto minX = [](const Rect &rect) { return std::min(rect.origin.x, rect.origin.x + rect.size.width); };
    const auto minY = [](const Rect &rect) { return std::min(rect.origin.y, rect.origin.y + rect.size.height); };
    const auto maxX = [](const Rect &rect) { return std::max(rect.origin.x, rect.origin.x + rect.size.width); };
    const auto maxY = [](const Rect &rect) { return std::max(rect.origin.y, rect.origin.y + rect.size.height); };
    region.frameMin = {
        static_cast<float>(minX(frame) * renderScale),
        static_cast<float>(minY(frame) * renderScale),
    };
    region.frameMax = {
        static_cast<float>(maxX(frame) * renderScale),
        static_cast<float>(maxY(frame) * renderScale),
    };
    region.atlasRect = {
        static_cast<float>(minX(atlas)),
        static_cast<float>(minY(atlas)),
        static_cast<float>(maxX(atlas)),
        static_cast<float>(maxY(atlas)),
    };
    region.sampleRect = {
        static_cast<float>(minX(sample)),
        static_cast<float>(minY(sample)),
        static_cast<float>(maxX(sample)),
        static_cast<float>(maxY(sample)),
    };
    return std::fabs(frame.size.width) * renderScale > 0 && std::fabs(frame.size.height) * renderScale > 0;
}

FilterPipelines::FilterPipelines(Device &device, FrameEncoder &encoder)
    : device_(device),
      encoder_(encoder),
      vertex_(device.device()),
      fragments_{
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device()),
      },
      vibrantCompositeFragment_(device.device()) {}

FilterPipelines::~FilterPipelines() {
    VkDevice vkDevice = device_.device();
    for (auto &[_, handle] : vibrantCompositePipelines_) {
        if (handle != VK_NULL_HANDLE) {
            vkDestroyPipeline(vkDevice, handle, nullptr);
        }
    }
    for (auto &[_, handle] : pipelines_) {
        if (handle != VK_NULL_HANDLE) {
            vkDestroyPipeline(vkDevice, handle, nullptr);
        }
    }
    if (vibrantCompositePipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, vibrantCompositePipelineLayout_, nullptr);
    }
    if (vibrantCompositeLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, vibrantCompositeLayout_, nullptr);
    }
    if (pipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, pipelineLayout_, nullptr);
    }
    if (layout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, layout_, nullptr);
    }
}

bool FilterPipelines::ensureInitialized() {
    if (initialized_) {
        return pipelineLayout_ != VK_NULL_HANDLE && vibrantCompositePipelineLayout_ != VK_NULL_HANDLE;
    }
    initialized_ = true;

    const std::span<const uint32_t> fragSources[kKindCount] = {
        kFilter0FragSpv,
        kFilter1FragSpv,
        kFilter2FragSpv,
        kFilter3FragSpv,
        kFilter4FragSpv,
        kFilter5FragSpv,
        kFilter6FragSpv,
        kFilter7FragSpv,
        kFilter8FragSpv,
        kFilter9FragSpv,
    };
    if (vertex_.create(kFilterVertSpv) != VK_SUCCESS) {
        return false;
    }
    for (size_t index = 0; index < kKindCount; ++index) {
        if (fragments_[index].create(fragSources[index]) != VK_SUCCESS) {
            return false;
        }
    }
    if (vibrantCompositeFragment_.create(kVibrantCompositeFragSpv) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding bindings[3]{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[2].binding = 2;
    bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[2].descriptorCount = 1;
    bindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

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
    if (vkCreatePipelineLayout(device_.device(), &layoutInfo, nullptr, &pipelineLayout_) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding compositeBindings[4]{};
    compositeBindings[0].binding = 0;
    compositeBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    compositeBindings[0].descriptorCount = 1;
    compositeBindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    compositeBindings[1].binding = 1;
    compositeBindings[1].descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
    compositeBindings[1].descriptorCount = 1;
    compositeBindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    compositeBindings[2].binding = 2;
    compositeBindings[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    compositeBindings[2].descriptorCount = 1;
    compositeBindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    compositeBindings[3].binding = 3;
    compositeBindings[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    compositeBindings[3].descriptorCount = 1;
    compositeBindings[3].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo compositeSetInfo{};
    compositeSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    compositeSetInfo.bindingCount = 4;
    compositeSetInfo.pBindings = compositeBindings;
    if (vkCreateDescriptorSetLayout(device_.device(), &compositeSetInfo, nullptr, &vibrantCompositeLayout_) !=
        VK_SUCCESS) {
        return false;
    }

    VkPipelineLayoutCreateInfo compositeLayoutInfo{};
    compositeLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    compositeLayoutInfo.setLayoutCount = 1;
    compositeLayoutInfo.pSetLayouts = &vibrantCompositeLayout_;
    return vkCreatePipelineLayout(
        device_.device(),
        &compositeLayoutInfo,
        nullptr,
        &vibrantCompositePipelineLayout_
    ) == VK_SUCCESS;
}

VkPipeline FilterPipelines::pipeline(Kind kind, VkFormat format) {
    const uint32_t index = static_cast<uint32_t>(kind);
    if (format == VK_FORMAT_UNDEFINED || index >= kKindCount || !ensureInitialized()) {
        return VK_NULL_HANDLE;
    }
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | index;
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
    stages[1].module = fragments_[index].handle();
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

VkPipeline FilterPipelines::vibrantCompositePipeline(VkFormat format, RenderPassMode passMode) {
    if (format == VK_FORMAT_UNDEFINED ||
        !device_.capabilities().supportsRasterizationOrderColorAttachmentAccess ||
        !ensureInitialized()) {
        return VK_NULL_HANDLE;
    }
    if (passMode == RenderPassMode::standard) {
        passMode = RenderPassMode::programmableBlend;
    }
    const uint64_t key = (static_cast<uint64_t>(passMode) << 48) | static_cast<uint64_t>(format);
    const auto found = vibrantCompositePipelines_.find(key);
    if (found != vibrantCompositePipelines_.end()) {
        return found->second;
    }
    VkRenderPass renderPass = encoder_.compatibleRenderPass(format, passMode);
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
    stages[1].module = vibrantCompositeFragment_.handle();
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

    VkPipelineColorBlendAttachmentState colorAttachments[2]{};
    colorAttachments[0].blendEnable = VK_FALSE;
    colorAttachments[0].colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT |
        VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT |
        VK_COLOR_COMPONENT_A_BIT;
    colorAttachments[1].blendEnable = VK_FALSE;
    colorAttachments[1].colorWriteMask = 0;

    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    #if defined( VK_EXT_rasterization_order_attachment_access )
    colorBlend.flags = VK_PIPELINE_COLOR_BLEND_STATE_CREATE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_BIT_EXT;
    #endif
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
    pipelineInfo.layout = vibrantCompositePipelineLayout_;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &created) !=
        VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    vibrantCompositePipelines_.emplace(key, created);
    return created;
}

bool FilterPipelines::recordVibrantComposite(
    FrameEncoder &encoder,
    size_t operation,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    VkFormat format,
    const VibrantCompositeParameters &parameters,
    std::span<const RoundedClipData> clips,
    const rendering::SurfaceRef &coverage,
    VkImageView placeholderCoverageView,
    std::array<uint32_t, 4> scissorRect
) {
    if (vibrantCompositePipeline(format, RenderPassMode::programmableBlend) == VK_NULL_HANDLE) {
        return false;
    }
    Image *coverageImage = coverage ? image(coverage) : nullptr;
    const VkImageView coverageView = coverageImage ? coverageImage->view() : placeholderCoverageView;
    if (coverageView == VK_NULL_HANDLE) {
        return false;
    }
    const VkFormat coverageFormat = coverageImage ? coverageImage->format() : VK_FORMAT_R8G8B8A8_UNORM;
    const VkFilter filter = device_.capabilities().supportsLinearFiltering(coverageFormat)
        ? VK_FILTER_LINEAR
        : VK_FILTER_NEAREST;
    const VkSampler sampler = device_.sampler(filter, filter, VK_SAMPLER_MIPMAP_MODE_NEAREST, true);

    const BufferAllocation parameterData = uploads.allocate(&parameters, sizeof(parameters), storageOffsetAlignment);
    if (!parameterData) {
        return false;
    }
    BufferAllocation clipData;
    if (clips.empty()) {
        const RoundedClipData empty{};
        clipData = uploads.allocate(&empty, sizeof(empty), storageOffsetAlignment);
    } else {
        clipData = uploads.allocate(clips.data(), clips.size() * sizeof(RoundedClipData), storageOffsetAlignment);
    }
    if (!clipData) {
        return false;
    }

    encoder.markUsesProgrammableBlend(operation);
    VkDescriptorSetLayout layout = vibrantCompositeLayout_;
    VkPipelineLayout pipeLayout = vibrantCompositePipelineLayout_;
    DescriptorArena *descriptors = &encoder.descriptors();
    const void *coverageRoot = coverageImage ? coverageImage->root() : nullptr;
    std::vector<rendering::SurfaceRef> reads;
    if (coverage) {
        reads.push_back(coverage);
    }
    encoder.addDraw(
        operation,
        reads,
        [this,
         layout,
         pipeLayout,
         descriptors,
         clipData,
         parameterData,
         coverageView,
         sampler,
         scissorRect,
         coverageRoot](VkCommandBuffer cmd, const DrawTarget &target, AuditRecord *audit) {
            if (audit && coverageRoot) {
                audit->reads.push_back(coverageRoot);
            }
            if (target.colorInputView == VK_NULL_HANDLE) {
                return;
            }
            VkPipeline state = vibrantCompositePipeline(target.format, target.passMode);
            if (state == VK_NULL_HANDLE) {
                return;
            }
            const VkDescriptorSet set = descriptors->allocate(layout, {
                DescriptorBinding::storageBuffer(0, clipData),
                DescriptorBinding::inputAttachment(1, target.colorInputView),
                DescriptorBinding::combinedImageSampler(2, coverageView, sampler),
                DescriptorBinding::storageBuffer(3, parameterData),
            });
            if (set == VK_NULL_HANDLE) {
                return;
            }
            VkViewport vp{
                static_cast<float>(scissorRect[0]),
                static_cast<float>(scissorRect[1]),
                static_cast<float>(scissorRect[2]),
                static_cast<float>(scissorRect[3]),
                0.0f,
                1.0f,
            };
            VkRect2D sc{
                {static_cast<int32_t>(scissorRect[0]), static_cast<int32_t>(scissorRect[1])},
                {scissorRect[2], scissorRect[3]},
            };
            vkCmdSetViewport(cmd, 0, 1, &vp);
            vkCmdSetScissor(cmd, 0, 1, &sc);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, state);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &set, 0, nullptr);
            vkCmdDraw(cmd, 4, 1, 0, 0);

            VkViewport fullViewport{
                0.0f,
                0.0f,
                static_cast<float>(target.width),
                static_cast<float>(target.height),
                0.0f,
                1.0f,
            };
            VkRect2D fullScissor{{0, 0}, {target.width, target.height}};
            vkCmdSetViewport(cmd, 0, 1, &fullViewport);
            vkCmdSetScissor(cmd, 0, 1, &fullScissor);
        }
    );
    return true;
}

bool FilterPipelines::record(
    Kind kind,
    FrameEncoder &encoder,
    DescriptorArena &descriptors,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    const rendering::SurfaceRef &output,
    const rendering::SurfaceRef &input,
    const rendering::SurfaceRef &secondary,
    std::span<const uint8_t> parameters,
    std::optional<std::array<uint32_t, 4>> viewport
) {
    const Image *target = image(output);
    Image *inputImage = image(input);
    Image *secondaryImage = secondary ? image(secondary) : inputImage;
    VkPipeline pass = target ? pipeline(kind, target->format()) : VK_NULL_HANDLE;
    if (pass == VK_NULL_HANDLE || !inputImage || !secondaryImage) {
        return false;
    }

    const size_t alignedSize = (parameters.size() + 15) & ~size_t{15};
    const BufferAllocation parameterData = uploads.allocate(alignedSize, storageOffsetAlignment);
    if (!parameterData) {
        return false;
    }
    std::memset(parameterData.mapped, 0, parameterData.size);
    if (!parameters.empty()) {
        std::memcpy(parameterData.mapped, parameters.data(), parameters.size());
    }

    const auto samplerFor = [&](VkFormat format) {
        const VkFilter filter = device_.capabilities().supportsLinearFiltering(format)
            ? VK_FILTER_LINEAR
            : VK_FILTER_NEAREST;
        return device_.sampler(filter, filter, VK_SAMPLER_MIPMAP_MODE_NEAREST, true);
    };

    const VkDescriptorSet set = descriptors.allocate(layout_, {
        DescriptorBinding::combinedImageSampler(0, inputImage->view(), samplerFor(inputImage->format())),
        DescriptorBinding::combinedImageSampler(1, secondaryImage->view(), samplerFor(secondaryImage->format())),
        DescriptorBinding::storageBuffer(2, parameterData),
    });
    if (set == VK_NULL_HANDLE) {
        return false;
    }

    VkPipelineLayout pipeLayout = pipelineLayout_;
    const void *inputRoot = inputImage->root();
    const void *secondaryRoot = secondary ? secondaryImage->root() : nullptr;
    const uint32_t passWidth = viewport
        ? ((*viewport)[0] + (*viewport)[2])
        : static_cast<uint32_t>(output->description().requestedWidth);
    const uint32_t passHeight = viewport
        ? ((*viewport)[1] + (*viewport)[3])
        : static_cast<uint32_t>(output->description().requestedHeight);
    const size_t operation = encoder.beginDraw({
        output,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {},
        passWidth,
        passHeight,
        !viewport.has_value(),
    });
    encoder.addDraw(operation, {input, secondary}, [pass, pipeLayout, set, inputRoot, secondaryRoot, viewport](
        VkCommandBuffer cmd,
        const DrawTarget &,
        AuditRecord *audit
    ) {
        if (audit) {
            audit->reads.push_back(inputRoot);
            if (secondaryRoot) {
                audit->reads.push_back(secondaryRoot);
            }
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &set, 0, nullptr);
        if (viewport) {
            const auto &vp = *viewport;
            VkViewport vkViewport{
                static_cast<float>(vp[0]),
                static_cast<float>(vp[1]),
                static_cast<float>(vp[2]),
                static_cast<float>(vp[3]),
                0.0f,
                1.0f,
            };
            VkRect2D vkScissor{{static_cast<int32_t>(vp[0]), static_cast<int32_t>(vp[1])}, {vp[2], vp[3]}};
            vkCmdSetViewport(cmd, 0, 1, &vkViewport);
            vkCmdSetScissor(cmd, 0, 1, &vkScissor);
        }
        vkCmdDraw(cmd, 4, 1, 0, 0);
    });
    encoder.endDraw(operation);
    return true;
}

bool FilterPipelines::recordBatch(
    Kind kind,
    FrameEncoder &encoder,
    DescriptorArena &descriptors,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    const rendering::SurfaceRef &output,
    std::span<const BatchItem> items
) {
    if (items.empty()) {
        return false;
    }
    const Image *target = image(output);
    VkPipeline pass = target ? pipeline(kind, target->format()) : VK_NULL_HANDLE;
    if (pass == VK_NULL_HANDLE) {
        return false;
    }

    const auto samplerFor = [&](VkFormat format) {
        const VkFilter filter = device_.capabilities().supportsLinearFiltering(format)
            ? VK_FILTER_LINEAR
            : VK_FILTER_NEAREST;
        return device_.sampler(filter, filter, VK_SAMPLER_MIPMAP_MODE_NEAREST, true);
    };

    struct PreparedDraw {
        VkDescriptorSet set = VK_NULL_HANDLE;
        std::array<uint32_t, 4> viewport{};
        const void *inputRoot = nullptr;
        const void *secondaryRoot = nullptr;
    };

    const uint32_t targetWidth = target->width();
    const uint32_t targetHeight = target->height();
    std::vector<PreparedDraw> prepared;
    prepared.reserve(items.size());
    std::vector<rendering::SurfaceRef> reads;
    reads.reserve(items.size() * 2);

    for (const BatchItem &item : items) {
        Image *inputImage = image(item.input);
        Image *secondaryImage = item.secondary ? image(item.secondary) : inputImage;
        if (!inputImage || !secondaryImage) {
            return false;
        }
        const auto &vp = item.viewport;
        if (vp[2] == 0 || vp[3] == 0 || vp[0] + vp[2] > targetWidth || vp[1] + vp[3] > targetHeight) {
            return false;
        }
        const size_t alignedSize = (item.parameters.size() + 15) & ~size_t{15};
        const BufferAllocation parameterData = uploads.allocate(alignedSize, storageOffsetAlignment);
        if (!parameterData) {
            return false;
        }
        std::memset(parameterData.mapped, 0, parameterData.size);
        if (!item.parameters.empty()) {
            std::memcpy(parameterData.mapped, item.parameters.data(), item.parameters.size());
        }
        const VkDescriptorSet set = descriptors.allocate(layout_, {
            DescriptorBinding::combinedImageSampler(0, inputImage->view(), samplerFor(inputImage->format())),
            DescriptorBinding::combinedImageSampler(1, secondaryImage->view(), samplerFor(secondaryImage->format())),
            DescriptorBinding::storageBuffer(2, parameterData),
        });
        if (set == VK_NULL_HANDLE) {
            return false;
        }
        prepared.push_back({
            set,
            vp,
            inputImage->root(),
            item.secondary ? secondaryImage->root() : nullptr,
        });
        reads.push_back(item.input);
        if (item.secondary) {
            reads.push_back(item.secondary);
        }
    }

    VkPipelineLayout pipeLayout = pipelineLayout_;
    const size_t operation = encoder.beginDraw({
        output,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {},
    });
    encoder.addDraw(operation, reads, [pass, pipeLayout, prepared = std::move(prepared)](
        VkCommandBuffer cmd,
        const DrawTarget &drawTarget,
        AuditRecord *audit
    ) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass);
        for (const PreparedDraw &draw : prepared) {
            if (audit) {
                audit->reads.push_back(draw.inputRoot);
                if (draw.secondaryRoot) {
                    audit->reads.push_back(draw.secondaryRoot);
                }
            }
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &draw.set, 0, nullptr);
            VkViewport vkViewport{
                static_cast<float>(draw.viewport[0]),
                static_cast<float>(draw.viewport[1]),
                static_cast<float>(draw.viewport[2]),
                static_cast<float>(draw.viewport[3]),
                0.0f,
                1.0f,
            };
            VkRect2D vkScissor{
                {static_cast<int32_t>(draw.viewport[0]), static_cast<int32_t>(draw.viewport[1])},
                {draw.viewport[2], draw.viewport[3]},
            };
            vkCmdSetViewport(cmd, 0, 1, &vkViewport);
            vkCmdSetScissor(cmd, 0, 1, &vkScissor);
            vkCmdDraw(cmd, 4, 1, 0, 0);
        }
        if (drawTarget.image) {
            VkViewport fullViewport{
                0.0f,
                0.0f,
                static_cast<float>(drawTarget.image->width()),
                static_cast<float>(drawTarget.image->height()),
                0.0f,
                1.0f,
            };
            VkRect2D fullScissor{{0, 0}, {drawTarget.image->width(), drawTarget.image->height()}};
            vkCmdSetViewport(cmd, 0, 1, &fullViewport);
            vkCmdSetScissor(cmd, 0, 1, &fullScissor);
        }
    });
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::vulkan
