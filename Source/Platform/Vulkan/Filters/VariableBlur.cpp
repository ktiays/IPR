//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Filters/VariableBlur.h"
#include "Vulkan/PixelFormat.h"
#include <cstring>
#include <memory>
#include <vector>

namespace ipr::vulkan {

using rendering::SurfaceRef;

namespace {

const uint32_t kVariableBlurCopy8Spv[] =
    #include "Shaders/VariableBlurCopy8.comp.inc"
    ;

const uint32_t kVariableBlurCopy16FSpv[] =
    #include "Shaders/VariableBlurCopy16F.comp.inc"
    ;

const uint32_t kVariableBlurMirrorCopy8Spv[] =
    #include "Shaders/VariableBlurMirrorCopy8.comp.inc"
    ;

const uint32_t kVariableBlurMirrorCopy16FSpv[] =
    #include "Shaders/VariableBlurMirrorCopy16F.comp.inc"
    ;

const uint32_t kVariableBlurDownsample8Spv[] =
    #include "Shaders/VariableBlurDownsample8.comp.inc"
    ;

const uint32_t kVariableBlurDownsample16FSpv[] =
    #include "Shaders/VariableBlurDownsample16F.comp.inc"
    ;

const uint32_t kVariableBlurVertSpv[] =
    #include "Shaders/VariableBlur.vert.inc"
    ;

const uint32_t kVariableBlurFragSpv[] =
    #include "Shaders/VariableBlur.frag.inc"
    ;

struct CopyUniforms {
    InputRegionData input;
    std::array<float, 2> origin{};
    uint32_t width = 0;
    uint32_t height = 0;
};
static_assert(sizeof(CopyUniforms) == 64, "std430 layout of CopyUniforms");

struct MirrorCopyUniforms {
    InputRegionData input;
    std::array<float, 2> origin{};
    std::array<float, 2> clampMin{};
    std::array<float, 2> clampMax{};
    uint32_t width = 0;
    uint32_t height = 0;
    int32_t skipsBaseLevel = 0;
    std::array<int32_t, 3> padding{};
};
static_assert(sizeof(MirrorCopyUniforms) == 96, "std430 layout of MirrorCopyUniforms");

struct DownsampleUniforms {
    std::array<float, 2> texel{};
    uint32_t width = 0;
    uint32_t height = 0;
};
static_assert(sizeof(DownsampleUniforms) == 16, "std430 layout of DownsampleUniforms");

struct DrawUniforms {
    std::array<float, 4> maskAtlasRect{};
    std::array<float, 4> maskSampleRect{};
    std::array<float, 2> maskFrameMin{};
    std::array<float, 2> maskFrameMax{};
    std::array<float, 4> fillMaskAtlasRect{};
    std::array<float, 4> fillMaskSampleRect{};
    std::array<float, 2> fillMaskFrameMin{};
    std::array<float, 2> fillMaskFrameMax{};
    std::array<float, 2> inputFrameMin{};
    std::array<float, 2> inputFrameMax{};
    std::array<float, 2> chainOrigin{};
    std::array<float, 2> chainSize{};
    std::array<float, 2> tap{};
    std::array<float, 2> drawableSize{};
    float maxBlur = 0;
    float fillRadius = 0;
    float darkenOpacity = 0;
    float lightenOpacity = 0;
    float normalOpacity = 0;
    int32_t hasMask = 0;
    int32_t hasFillMask = 0;
    int32_t drawsFill = 0;
    int32_t normalizesEdges = 0;
    int32_t fade = 0;
    std::array<int32_t, 2> padding{};
};
static_assert(sizeof(DrawUniforms) == 192, "std430 layout of VariableBlurUniforms");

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

} // namespace

VariableBlurPipelines::VariableBlurPipelines(Device &device, FrameEncoder &encoder)
    : device_(device),
      encoder_(encoder),
      copy8_(device.device()),
      copy16F_(device.device()),
      mirror8_(device.device()),
      mirror16F_(device.device()),
      downsample8_(device.device()),
      downsample16F_(device.device()),
      drawVert_(device.device()),
      drawFrag_(device.device()) {}

VariableBlurPipelines::~VariableBlurPipelines() {
    VkDevice vkDevice = device_.device();
    for (auto &[_, handle] : kernels_) {
        if (handle != VK_NULL_HANDLE) {
            vkDestroyPipeline(vkDevice, handle, nullptr);
        }
    }
    for (auto &[_, handle] : draws_) {
        if (handle != VK_NULL_HANDLE) {
            vkDestroyPipeline(vkDevice, handle, nullptr);
        }
    }
    if (drawPipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, drawPipelineLayout_, nullptr);
    }
    if (drawLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, drawLayout_, nullptr);
    }
    if (kernelPipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, kernelPipelineLayout_, nullptr);
    }
    if (kernelLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, kernelLayout_, nullptr);
    }
}

VkFormat VariableBlurPipelines::chainFormat(VkFormat destinationFormat, const DeviceCapabilities &capabilities) {
    VkFormat chosen = VK_FORMAT_UNDEFINED;
    switch (destinationFormat) {
        case VK_FORMAT_B8G8R8A8_UNORM:
        case VK_FORMAT_R8G8B8A8_UNORM:
            chosen = VK_FORMAT_R8G8B8A8_UNORM;
            break;
        case VK_FORMAT_R16G16B16A16_SFLOAT:
        case VK_FORMAT_R16G16B16A16_UNORM:
            chosen = VK_FORMAT_R16G16B16A16_SFLOAT;
            break;
        default:
            return VK_FORMAT_UNDEFINED;
    }
    if (!capabilities.supportsFormat(chosen, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT)) {
        return VK_FORMAT_UNDEFINED;
    }
    return chosen;
}

bool VariableBlurPipelines::ensureInitialized() {
    if (initialized_) {
        return kernelPipelineLayout_ != VK_NULL_HANDLE && drawPipelineLayout_ != VK_NULL_HANDLE;
    }
    initialized_ = true;

    if (copy8_.create(kVariableBlurCopy8Spv) != VK_SUCCESS ||
        copy16F_.create(kVariableBlurCopy16FSpv) != VK_SUCCESS ||
        mirror8_.create(kVariableBlurMirrorCopy8Spv) != VK_SUCCESS ||
        mirror16F_.create(kVariableBlurMirrorCopy16FSpv) != VK_SUCCESS ||
        downsample8_.create(kVariableBlurDownsample8Spv) != VK_SUCCESS ||
        downsample16F_.create(kVariableBlurDownsample16FSpv) != VK_SUCCESS ||
        drawVert_.create(kVariableBlurVertSpv) != VK_SUCCESS ||
        drawFrag_.create(kVariableBlurFragSpv) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding kernelBindings[3]{};
    kernelBindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    kernelBindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    kernelBindings[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};

    VkDescriptorSetLayoutCreateInfo kernelSetInfo{};
    kernelSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    kernelSetInfo.bindingCount = 3;
    kernelSetInfo.pBindings = kernelBindings;
    if (vkCreateDescriptorSetLayout(device_.device(), &kernelSetInfo, nullptr, &kernelLayout_) != VK_SUCCESS) {
        return false;
    }

    VkPipelineLayoutCreateInfo kernelLayoutInfo{};
    kernelLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    kernelLayoutInfo.setLayoutCount = 1;
    kernelLayoutInfo.pSetLayouts = &kernelLayout_;
    if (vkCreatePipelineLayout(device_.device(), &kernelLayoutInfo, nullptr, &kernelPipelineLayout_) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding drawBindings[4]{};
    drawBindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    drawBindings[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    drawBindings[2] = {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    drawBindings[3] = {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};

    VkDescriptorSetLayoutCreateInfo drawSetInfo{};
    drawSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    drawSetInfo.bindingCount = 4;
    drawSetInfo.pBindings = drawBindings;
    if (vkCreateDescriptorSetLayout(device_.device(), &drawSetInfo, nullptr, &drawLayout_) != VK_SUCCESS) {
        return false;
    }

    VkPipelineLayoutCreateInfo drawLayoutInfo{};
    drawLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    drawLayoutInfo.setLayoutCount = 1;
    drawLayoutInfo.pSetLayouts = &drawLayout_;
    return vkCreatePipelineLayout(device_.device(), &drawLayoutInfo, nullptr, &drawPipelineLayout_) == VK_SUCCESS;
}

VkPipeline VariableBlurPipelines::kernelPipeline(Kernel kind, VkFormat storageFormat) {
    if (!ensureInitialized() ||
        (storageFormat != VK_FORMAT_R8G8B8A8_UNORM && storageFormat != VK_FORMAT_R16G16B16A16_SFLOAT)) {
        return VK_NULL_HANDLE;
    }
    const uint64_t key = (static_cast<uint64_t>(storageFormat) << 8) | static_cast<uint64_t>(kind);
    const auto found = kernels_.find(key);
    if (found != kernels_.end()) {
        return found->second;
    }

    const bool float16 = storageFormat == VK_FORMAT_R16G16B16A16_SFLOAT;
    VkShaderModule module = VK_NULL_HANDLE;
    switch (kind) {
        case Kernel::copy:
            module = float16 ? copy16F_.handle() : copy8_.handle();
            break;
        case Kernel::mirrorCopy:
            module = float16 ? mirror16F_.handle() : mirror8_.handle();
            break;
        case Kernel::downsample:
            module = float16 ? downsample16F_.handle() : downsample8_.handle();
            break;
    }

    VkComputePipelineCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    createInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    createInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    createInfo.stage.module = module;
    createInfo.stage.pName = "main";
    createInfo.layout = kernelPipelineLayout_;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateComputePipelines(device_.device(), device_.pipelineCache(), 1, &createInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    kernels_.emplace(key, created);
    return created;
}

VkPipeline VariableBlurPipelines::drawPipeline(VkFormat format) {
    if (format == VK_FORMAT_UNDEFINED ||
        !ensureInitialized() ||
        !device_.capabilities().supportsFormat(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false)) {
        return VK_NULL_HANDLE;
    }
    const uint64_t key = static_cast<uint64_t>(format);
    const auto found = draws_.find(key);
    if (found != draws_.end()) {
        return found->second;
    }
    VkRenderPass renderPass = encoder_.compatibleRenderPass(format);
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = drawVert_.handle();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = drawFrag_.handle();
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
    pipelineInfo.layout = drawPipelineLayout_;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    draws_.emplace(key, created);
    return created;
}

std::optional<rendering::BackdropChain> VariableBlurPipelines::buildChain(
    BlurContext &context,
    const VariableBlurChainSource &source,
    const rendering::VariableBlurChain &layout,
    VkFormat destinationFormat,
    std::string &failure
) {
    Image *input = image(source.input);
    const VkFormat format = chainFormat(destinationFormat, device_.capabilities());
    const Kernel first = source.mirrored ? Kernel::mirrorCopy : Kernel::copy;
    const VkPipeline copyPipeline = kernelPipeline(first, format);
    const VkPipeline downsamplePipeline = kernelPipeline(Kernel::downsample, format);
    if (!input || copyPipeline == VK_NULL_HANDLE || downsamplePipeline == VK_NULL_HANDLE) {
        failure = "variable blur pipelines are unavailable";
        return std::nullopt;
    }

    const uint32_t width = layout.width();
    const uint32_t height = layout.height();
    const int count = layout.count();
    if (width == 0 || height == 0 || count < 1) {
        failure = "the chain holds no texel";
        return std::nullopt;
    }

    const SurfaceRef chain = context.acquireMipmapped(
        width,
        height,
        format,
        TextureUsage::ShaderRead | TextureUsage::ShaderWrite
    );
    Image *chainImage = image(chain);
    if (!chainImage || static_cast<int>(chainImage->mipLevelCount()) < count) {
        if (chain) {
            context.release(chain);
        }
        failure = "the chain's image could not be allocated";
        return std::nullopt;
    }

    const std::array<float, 2> origin = {
        static_cast<float>(-layout.originX),
        static_cast<float>(-layout.originY),
    };
    BufferAllocation copyData;
    if (source.mirrored) {
        MirrorCopyUniforms uniforms;
        uniforms.input = source.region;
        uniforms.origin = origin;
        uniforms.clampMin = source.clampMin;
        uniforms.clampMax = source.clampMax;
        uniforms.width = width;
        uniforms.height = height;
        uniforms.skipsBaseLevel = layout.skipsBaseLevel ? 1 : 0;
        copyData = upload(context, &uniforms, sizeof(uniforms));
    } else {
        CopyUniforms uniforms;
        uniforms.input = source.region;
        uniforms.origin = origin;
        uniforms.width = width;
        uniforms.height = height;
        copyData = upload(context, &uniforms, sizeof(uniforms));
    }
    if (!copyData) {
        context.release(chain);
        failure = "upload memory is exhausted";
        return std::nullopt;
    }

    const VkFilter inputFilter = device_.capabilities().supportsLinearFiltering(input->format())
        ? VK_FILTER_LINEAR
        : VK_FILTER_NEAREST;
    const VkSampler inputSampler = device_.sampler(
        inputFilter,
        inputFilter,
        VK_SAMPLER_MIPMAP_MODE_NEAREST,
        true
    );
    const VkFilter chainFilter = device_.capabilities().supportsLinearFiltering(format)
        ? VK_FILTER_LINEAR
        : VK_FILTER_NEAREST;
    const VkSampler chainLevelSampler = device_.sampler(
        chainFilter,
        chainFilter,
        VK_SAMPLER_MIPMAP_MODE_NEAREST,
        true
    );

    struct LevelDispatch {
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        uint32_t groupsX = 0;
        uint32_t groupsY = 0;
    };
    std::vector<LevelDispatch> dispatches;
    dispatches.reserve(static_cast<size_t>(count));

    const VkDescriptorSet copySet = context.descriptors.allocate(kernelLayout_, {
        DescriptorBinding::combinedImageSampler(0, input->view(), inputSampler),
        DescriptorBinding::storageImage(1, chainImage->mipView(0), VK_IMAGE_LAYOUT_GENERAL),
        DescriptorBinding::storageBuffer(2, copyData),
    });
    if (copySet == VK_NULL_HANDLE) {
        context.release(chain);
        failure = "descriptor memory is exhausted";
        return std::nullopt;
    }
    dispatches.push_back({
        copyPipeline,
        copySet,
        (width + 15) / 16,
        (height + 15) / 16,
    });

    for (int level = 1; level < count; ++level) {
        DownsampleUniforms uniforms;
        uniforms.width = width >> level;
        uniforms.height = height >> level;
        if (uniforms.width == 0 || uniforms.height == 0) {
            break;
        }
        uniforms.texel = {
            1.0f / static_cast<float>(uniforms.width),
            1.0f / static_cast<float>(uniforms.height),
        };
        const BufferAllocation data = upload(context, &uniforms, sizeof(uniforms));
        if (!data) {
            context.release(chain);
            failure = "upload memory is exhausted";
            return std::nullopt;
        }
        const VkDescriptorSet levelSet = context.descriptors.allocate(kernelLayout_, {
            DescriptorBinding::combinedImageSampler(
                0,
                chainImage->mipView(static_cast<uint32_t>(level - 1)),
                chainLevelSampler,
                VK_IMAGE_LAYOUT_GENERAL
            ),
            DescriptorBinding::storageImage(
                1,
                chainImage->mipView(static_cast<uint32_t>(level)),
                VK_IMAGE_LAYOUT_GENERAL
            ),
            DescriptorBinding::storageBuffer(2, data),
        });
        if (levelSet == VK_NULL_HANDLE) {
            context.release(chain);
            failure = "descriptor memory is exhausted";
            return std::nullopt;
        }
        dispatches.push_back({
            downsamplePipeline,
            levelSet,
            (uniforms.width + 15) / 16,
            (uniforms.height + 15) / 16,
        });
    }

    VkPipelineLayout pipeLayout = kernelPipelineLayout_;
    const void *inputRoot = input->root();
    const void *chainRoot = chainImage->root();
    context.encoder.addComputeDispatch(
        {source.input},
        {chain},
        [dispatches = std::move(dispatches), pipeLayout, inputRoot, chainRoot](
            VkCommandBuffer cmd,
            AuditRecord *audit
        ) {
            if (audit) {
                audit->reads.push_back(inputRoot);
                audit->writes.push_back(chainRoot);
            }
            for (size_t index = 0; index < dispatches.size(); ++index) {
                if (index > 0) {
                    VkMemoryBarrier barrier{};
                    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                    vkCmdPipelineBarrier(
                        cmd,
                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        0,
                        1,
                        &barrier,
                        0,
                        nullptr,
                        0,
                        nullptr
                    );
                }
                const LevelDispatch &step = dispatches[index];
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, step.pipeline);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeLayout, 0, 1, &step.set, 0, nullptr);
                vkCmdDispatch(cmd, step.groupsX, step.groupsY, 1);
            }
        }
    );

    rendering::BackdropChain result;
    result.texture = chain;
    result.sampled = context.surface(Image::leadingLevels(sharedImage(chain), static_cast<uint32_t>(count)));
    result.origin = origin;
    result.size = {static_cast<float>(width), static_cast<float>(height)};
    result.scale = layout.skipsBaseLevel ? 0.5f : 1.0f;
    if (!result.sampled) {
        context.release(chain);
        failure = "the chain's levels could not be viewed";
        return std::nullopt;
    }
    return result;
}

SurfaceRef VariableBlurPipelines::draw(
    BlurContext &context,
    const rendering::VariableBlurDraw &draw,
    size_t width,
    size_t height,
    double renderScale,
    std::string &failure
) {
    const VkFormat format = imageFormat(draw.format, device_.capabilities());
    if (format == VK_FORMAT_UNDEFINED || width == 0 || height == 0) {
        failure = "the variable blur's format or size is invalid";
        return nullptr;
    }
    if (draw.transparent) {
        const SurfaceRef output = context.acquire(
            width,
            height,
            format,
            TextureUsage::RenderTarget | TextureUsage::ShaderRead
        );
        if (output) {
            context.encoder.endDraw(context.encoder.beginDraw({
                output,
                rendering::LoadAction::clear,
                rendering::StoreAction::store,
                {0, 0, 0, 0},
            }));
        }
        return output;
    }
    if (!draw.input || !draw.input->surface) {
        failure = "the variable blur has no input";
        return nullptr;
    }
    VkPipeline pipeline = drawPipeline(format);
    if (pipeline == VK_NULL_HANDLE) {
        failure = "variable blur pipelines are unavailable";
        return nullptr;
    }

    VariableBlurChainSource source;
    source.input = draw.input->surface;
    inputRegion(*draw.input, renderScale, source.region);
    const auto chain = buildChain(context, source, draw.chain, format, failure);
    if (!chain) {
        return nullptr;
    }

    DrawUniforms uniforms;
    uniforms.inputFrameMin = source.region.frameMin;
    uniforms.inputFrameMax = source.region.frameMax;
    uniforms.chainOrigin = chain->origin;
    uniforms.chainSize = chain->size;
    uniforms.tap = {0.25f / chain->size[0], 0.25f / chain->size[1]};
    uniforms.drawableSize = {static_cast<float>(width), static_cast<float>(height)};
    uniforms.maxBlur = draw.maxBlur;
    uniforms.fillRadius = draw.fillRadius;
    uniforms.darkenOpacity = draw.darkenOpacity;
    uniforms.lightenOpacity = draw.lightenOpacity;
    uniforms.normalOpacity = draw.normalOpacity;
    uniforms.drawsFill = draw.drawsFill ? 1 : 0;
    uniforms.normalizesEdges = draw.normalizesEdges ? 1 : 0;
    uniforms.fade = draw.fade ? 1 : 0;

    SurfaceRef maskSurface = draw.input->surface;
    SurfaceRef fillMaskSurface = draw.input->surface;
    if (draw.hasMask) {
        uniforms.hasMask = 1;
        InputRegionData region;
        if (draw.mask && draw.mask->surface) {
            inputRegion(*draw.mask, renderScale, region);
            uniforms.maskAtlasRect = region.atlasRect;
            uniforms.maskSampleRect = region.sampleRect;
            uniforms.maskFrameMin = region.frameMin;
            uniforms.maskFrameMax = region.frameMax;
            maskSurface = draw.mask->surface;
        }
    }
    if (draw.hasFillMask) {
        uniforms.hasFillMask = 1;
        InputRegionData region;
        if (draw.fillMask && draw.fillMask->surface) {
            inputRegion(*draw.fillMask, renderScale, region);
            uniforms.fillMaskAtlasRect = region.atlasRect;
            uniforms.fillMaskSampleRect = region.sampleRect;
            uniforms.fillMaskFrameMin = region.frameMin;
            uniforms.fillMaskFrameMax = region.frameMax;
            fillMaskSurface = draw.fillMask->surface;
        }
    }

    const BufferAllocation uniformData = upload(context, &uniforms, sizeof(uniforms));
    const SurfaceRef output = uniformData
        ? context.acquire(width, height, format, TextureUsage::RenderTarget | TextureUsage::ShaderRead)
        : nullptr;
    Image *sampledImage = image(chain->sampled);
    Image *maskImage = image(maskSurface);
    Image *fillMaskImage = image(fillMaskSurface);
    if (!output || !sampledImage || !maskImage || !fillMaskImage) {
        if (output) {
            context.release(output);
        }
        context.release(chain->texture);
        failure = uniformData ? "the output could not be allocated" : "upload memory is exhausted";
        return nullptr;
    }

    const auto samplerFor = [&](VkFormat imgFormat, bool mipmapped) {
        const bool canLinear = device_.capabilities().supportsLinearFiltering(imgFormat);
        const VkFilter filter = canLinear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        const VkSamplerMipmapMode mipMode = (mipmapped && canLinear)
            ? VK_SAMPLER_MIPMAP_MODE_LINEAR
            : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        return device_.sampler(filter, filter, mipMode, !mipmapped);
    };

    const VkDescriptorSet set = context.descriptors.allocate(drawLayout_, {
        DescriptorBinding::combinedImageSampler(0, sampledImage->view(), samplerFor(sampledImage->format(), true)),
        DescriptorBinding::combinedImageSampler(1, maskImage->view(), samplerFor(maskImage->format(), false)),
        DescriptorBinding::combinedImageSampler(2, fillMaskImage->view(), samplerFor(fillMaskImage->format(), false)),
        DescriptorBinding::storageBuffer(3, uniformData),
    });
    if (set == VK_NULL_HANDLE) {
        context.release(output);
        context.release(chain->texture);
        failure = "descriptor memory is exhausted";
        return nullptr;
    }

    VkPipelineLayout pipeLayout = drawPipelineLayout_;
    const void *sampledRoot = sampledImage->root();
    const void *maskRoot = maskImage->root();
    const void *fillMaskRoot = fillMaskImage->root();
    const size_t operation = context.encoder.beginDraw({
        output,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {0, 0, 0, 0},
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        true,
    });
    const SurfaceRef sampled = chain->sampled;
    context.encoder.addDraw(
        operation,
        {sampled, maskSurface, fillMaskSurface},
        [pipeline, pipeLayout, set, sampledRoot, maskRoot, fillMaskRoot](
            VkCommandBuffer cmd,
            const DrawTarget &,
            AuditRecord *audit
        ) {
            if (audit) {
                audit->reads.push_back(sampledRoot);
                audit->reads.push_back(maskRoot);
                audit->reads.push_back(fillMaskRoot);
            }
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &set, 0, nullptr);
            vkCmdDraw(cmd, 4, 1, 0, 0);
        }
    );
    context.encoder.endDraw(operation);
    context.release(chain->texture);
    return output;
}

} // namespace ipr::vulkan
