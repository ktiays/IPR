//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Filters/Glass.h"
#include "Vulkan/Filters/GlassUniforms.h"
#include <cmath>
#include <cstring>
#include <optional>
#include <vector>

namespace ipr::vulkan {

using rendering::SurfaceRef;

namespace {

const uint32_t kGlassVertSpv[] =
    #include "Shaders/Glass.vert.inc"
    ;

const uint32_t kGlassBackgroundFragSpv[] =
    #include "Shaders/GlassBackground.frag.inc"
    ;

const uint32_t kGlassBackgroundSDFFragSpv[] =
    #include "Shaders/GlassBackgroundSDF.frag.inc"
    ;

const uint32_t kGlassForegroundFragSpv[] =
    #include "Shaders/GlassForeground.frag.inc"
    ;

const uint32_t kGlassForegroundSDFFragSpv[] =
    #include "Shaders/GlassForegroundSDF.frag.inc"
    ;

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

bool createGlassLayout(
    VkDevice device,
    VkDescriptorSetLayout &outSetLayout,
    VkPipelineLayout &outPipelineLayout
) {
    const VkDescriptorSetLayoutBinding bindings[4] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };

    VkDescriptorSetLayoutCreateInfo setInfo{};
    setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setInfo.bindingCount = 4;
    setInfo.pBindings = bindings;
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

GlassPipelines::GlassPipelines(Device &device, FrameEncoder &encoder)
    : device_(device),
      encoder_(encoder),
      vertex_(device.device()),
      fragments_{
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device()),
          ShaderModule(device.device()),
      } {}

GlassPipelines::~GlassPipelines() {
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

bool GlassPipelines::ensureInitialized() {
    if (initialized_) {
        return pipelineLayout_ != VK_NULL_HANDLE;
    }
    initialized_ = true;

    const std::span<const uint32_t> fragSources[4] = {
        kGlassBackgroundFragSpv,
        kGlassBackgroundSDFFragSpv,
        kGlassForegroundFragSpv,
        kGlassForegroundSDFFragSpv,
    };
    if (vertex_.create(kGlassVertSpv) != VK_SUCCESS) {
        return false;
    }
    for (size_t index = 0; index < 4; ++index) {
        if (fragments_[index].create(fragSources[index]) != VK_SUCCESS) {
            return false;
        }
    }

    return createGlassLayout(device_.device(), layout_, pipelineLayout_);
}

VkPipeline GlassPipelines::pipeline(Kind kind, VkFormat format) {
    if (format == VK_FORMAT_UNDEFINED ||
        !ensureInitialized() ||
        !device_.capabilities().supportsFormat(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false)) {
        return VK_NULL_HANDLE;
    }
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(kind);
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
    stages[1].module = fragments_[static_cast<size_t>(kind)].handle();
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

SurfaceRef GlassPipelines::record(
    BlurContext &context,
    VkPipeline pipeline,
    const SurfaceRef &source,
    const SurfaceRef &shape,
    std::span<const BufferAllocation> buffers,
    size_t width,
    size_t height,
    VkFormat format
) {
    Image *sourceImage = image(source);
    Image *shapeImage = shape ? image(shape) : sourceImage;
    if (!sourceImage || !shapeImage) {
        return nullptr;
    }
    const SurfaceRef output = context.acquire(
        width,
        height,
        format,
        TextureUsage::RenderTarget | TextureUsage::ShaderRead
    );
    if (!output) {
        return nullptr;
    }

    const bool canLinearSource = device_.capabilities().supportsLinearFiltering(sourceImage->format());
    const VkFilter sourceFilter = canLinearSource ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    const VkSamplerMipmapMode sourceMip = canLinearSource
        ? VK_SAMPLER_MIPMAP_MODE_LINEAR
        : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    const VkSampler sourceSampler = device_.sampler(sourceFilter, sourceFilter, sourceMip, false);

    const bool canLinearShape = device_.capabilities().supportsLinearFiltering(shapeImage->format());
    const VkFilter shapeFilter = canLinearShape ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    const VkSampler shapeSampler = device_.sampler(shapeFilter, shapeFilter, VK_SAMPLER_MIPMAP_MODE_NEAREST, false);

    std::vector<DescriptorBinding> bindings;
    bindings.reserve(2 + buffers.size());
    bindings.push_back(DescriptorBinding::combinedImageSampler(0, sourceImage->view(), sourceSampler));
    bindings.push_back(DescriptorBinding::combinedImageSampler(1, shapeImage->view(), shapeSampler));
    for (uint32_t index = 0; index < buffers.size(); ++index) {
        bindings.push_back(DescriptorBinding::storageBuffer(2 + index, buffers[index]));
    }

    const VkDescriptorSet set = context.descriptors.allocate(layout_, bindings);
    if (set == VK_NULL_HANDLE) {
        context.release(output);
        return nullptr;
    }

    const void *sourceRoot = sourceImage->root();
    const void *shapeRoot = shape ? shapeImage->root() : nullptr;
    const VkPipelineLayout pipelineLayout = pipelineLayout_;
    const size_t operation = context.encoder.beginDraw({
        output,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {0, 0, 0, 0},
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        true,
    });
    context.encoder.addDraw(operation, {source, shape}, [pipeline, pipelineLayout, set, sourceRoot, shapeRoot](
        VkCommandBuffer cmd,
        const DrawTarget &,
        AuditRecord *audit
    ) {
        if (audit) {
            audit->reads.push_back(sourceRoot);
            if (shapeRoot) {
                audit->reads.push_back(shapeRoot);
            }
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &set, 0, nullptr);
        vkCmdDraw(cmd, 4, 1, 0, 0);
    });
    context.encoder.endDraw(operation);
    return output;
}

SurfaceRef GlassPipelines::drawBackground(
    BlurContext &context,
    VariableBlurPipelines &chains,
    const rendering::GlassBackgroundFilterDraw &draw,
    size_t width,
    size_t height,
    VkFormat format,
    std::string &failure
) {
    if (!draw.input || !draw.input->surface || width == 0 || height == 0) {
        failure = "the glass background has no input";
        return nullptr;
    }
    VkPipeline pass = pipeline(draw.sdf ? Kind::backgroundSDF : Kind::background, format);
    if (pass == VK_NULL_HANDLE) {
        failure = "the glass background's pipeline is missing";
        return nullptr;
    }
    SurfaceRef shape;
    if (!draw.sdf) {
        shape = draw.shape ? draw.shape->surface : nullptr;
        if (!shape) {
            failure = "the glass background's shape surface is missing";
            return nullptr;
        }
    }

    std::optional<rendering::BackdropChain> ownChain;
    SurfaceRef source = draw.input->surface;
    if (draw.chain) {
        VariableBlurChainSource chainSource;
        chainSource.input = draw.input->surface;
        inputRegion(*draw.input, draw.chainRenderScale, chainSource.region);
        chainSource.mirrored = true;
        chainSource.clampMin = {
            std::round(chainSource.region.frameMin[0]),
            std::round(chainSource.region.frameMin[1]),
        };
        chainSource.clampMax = {
            std::round(chainSource.region.frameMax[0]) - 1.0f,
            std::round(chainSource.region.frameMax[1]) - 1.0f,
        };
        ownChain = chains.buildChain(context, chainSource, *draw.chain, format, failure);
        if (!ownChain) {
            failure = "the blur chain could not be built: " + failure;
            return nullptr;
        }
        source = ownChain->sampled;
    } else if (draw.groupChain) {
        source = draw.groupChain->sampled;
    }

    const GlassDrawData drawData = glassDrawData(draw.geometry);
    const GlassBackgroundData &paramsData = draw.glass.params;
    const BufferAllocation params = upload(context, &paramsData, sizeof(paramsData));
    const BufferAllocation geometry = upload(context, &drawData, sizeof(drawData));
    SurfaceRef output;
    if (params && geometry) {
        const BufferAllocation buffers[2] = {params, geometry};
        output = record(context, pass, source, shape, buffers, width, height, format);
    }
    if (ownChain) {
        context.release(ownChain->texture);
    }
    if (!output) {
        failure = "the glass background could not be recorded";
    }
    return output;
}

SurfaceRef GlassPipelines::drawForeground(
    BlurContext &context,
    const rendering::GlassForegroundFilterDraw &draw,
    size_t width,
    size_t height,
    VkFormat format,
    std::string &failure
) {
    if (!draw.input || !draw.input->surface || width == 0 || height == 0) {
        failure = "the glass foreground has no input";
        return nullptr;
    }
    VkPipeline pass = pipeline(draw.sdf ? Kind::foregroundSDF : Kind::foreground, format);
    if (pass == VK_NULL_HANDLE) {
        failure = "the glass foreground's pipeline is missing";
        return nullptr;
    }
    SurfaceRef shape;
    if (!draw.sdf) {
        shape = draw.shape ? draw.shape->surface : nullptr;
        if (!shape) {
            failure = "the glass foreground's shape surface is missing";
            return nullptr;
        }
    }

    const GlassDrawData drawData = glassDrawData(draw.geometry);
    const BufferAllocation geometry = upload(context, &drawData, sizeof(drawData));
    const GlassForegroundData &paramsData = draw.params;
    const BufferAllocation params = upload(context, &paramsData, sizeof(paramsData));
    SurfaceRef output;
    if (geometry && params) {
        const BufferAllocation buffers[2] = {geometry, params};
        output = record(context, pass, draw.input->surface, shape, buffers, width, height, format);
    }
    if (!output) {
        failure = "the glass foreground could not be recorded";
    }
    return output;
}

} // namespace ipr::vulkan
