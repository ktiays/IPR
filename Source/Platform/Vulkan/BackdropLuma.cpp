//
//  Created by ktiays on 2026/11/17.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/BackdropLuma.h"
#include "Vulkan/Image.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace ipr::vulkan {

namespace {

const uint32_t kBackdropLumaAverageSpv[] =
    #include "Shaders/BackdropLumaAverage.comp.inc"
    ;

const uint32_t kBackdropLumaSumSpv[] =
    #include "Shaders/BackdropLumaSum.comp.inc"
    ;

struct BackdropLumaUniforms {
    uint32_t originX = 0;
    uint32_t originY = 0;
    uint32_t boundsX = 0;
    uint32_t boundsY = 0;
    uint32_t iterations = 0;
    uint32_t threadGroupCount = 0;
    uint32_t padding0 = 0;
    uint32_t padding1 = 0;
};
static_assert(sizeof(BackdropLumaUniforms) == 32, "std430 layout of BackdropLumaUniforms");

constexpr VkDeviceSize kResultBytes = 16;
constexpr uint32_t kSumThreads = 256;

} // namespace

BackdropLumaPipelines::BackdropLumaPipelines(Device &device)
    : device_(device),
      averageShader_(device.device()),
      sumShader_(device.device()) {}

BackdropLumaPipelines::~BackdropLumaPipelines() {
    VkDevice vkDevice = device_.device();
    if (averagePipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(vkDevice, averagePipeline_, nullptr);
    }
    if (sumPipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(vkDevice, sumPipeline_, nullptr);
    }
    if (averagePipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, averagePipelineLayout_, nullptr);
    }
    if (sumPipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, sumPipelineLayout_, nullptr);
    }
    if (averageLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, averageLayout_, nullptr);
    }
    if (sumLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, sumLayout_, nullptr);
    }
}

bool BackdropLumaPipelines::ensureInitialized() {
    if (initialized_) {
        return averagePipeline_ != VK_NULL_HANDLE && sumPipeline_ != VK_NULL_HANDLE;
    }
    initialized_ = true;

    if (averageShader_.create(kBackdropLumaAverageSpv) != VK_SUCCESS ||
        sumShader_.create(kBackdropLumaSumSpv) != VK_SUCCESS) {
        return false;
    }

    VkDevice vkDevice = device_.device();

    VkDescriptorSetLayoutBinding averageBindings[3]{};
    averageBindings[0].binding = 0;
    averageBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    averageBindings[0].descriptorCount = 1;
    averageBindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    averageBindings[1].binding = 1;
    averageBindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    averageBindings[1].descriptorCount = 1;
    averageBindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    averageBindings[2].binding = 2;
    averageBindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    averageBindings[2].descriptorCount = 1;
    averageBindings[2].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

    VkDescriptorSetLayoutCreateInfo averageSetInfo{};
    averageSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    averageSetInfo.bindingCount = 3;
    averageSetInfo.pBindings = averageBindings;
    if (vkCreateDescriptorSetLayout(vkDevice, &averageSetInfo, nullptr, &averageLayout_) != VK_SUCCESS) {
        return false;
    }

    VkPipelineLayoutCreateInfo averageLayoutInfo{};
    averageLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    averageLayoutInfo.setLayoutCount = 1;
    averageLayoutInfo.pSetLayouts = &averageLayout_;
    if (vkCreatePipelineLayout(vkDevice, &averageLayoutInfo, nullptr, &averagePipelineLayout_) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding sumBindings[3]{};
    sumBindings[0].binding = 0;
    sumBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    sumBindings[0].descriptorCount = 1;
    sumBindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    sumBindings[1].binding = 1;
    sumBindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    sumBindings[1].descriptorCount = 1;
    sumBindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    sumBindings[2].binding = 2;
    sumBindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    sumBindings[2].descriptorCount = 1;
    sumBindings[2].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

    VkDescriptorSetLayoutCreateInfo sumSetInfo{};
    sumSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    sumSetInfo.bindingCount = 3;
    sumSetInfo.pBindings = sumBindings;
    if (vkCreateDescriptorSetLayout(vkDevice, &sumSetInfo, nullptr, &sumLayout_) != VK_SUCCESS) {
        return false;
    }

    VkPipelineLayoutCreateInfo sumLayoutInfo{};
    sumLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    sumLayoutInfo.setLayoutCount = 1;
    sumLayoutInfo.pSetLayouts = &sumLayout_;
    if (vkCreatePipelineLayout(vkDevice, &sumLayoutInfo, nullptr, &sumPipelineLayout_) != VK_SUCCESS) {
        return false;
    }

    VkComputePipelineCreateInfo averagePipeInfo{};
    averagePipeInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    averagePipeInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    averagePipeInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    averagePipeInfo.stage.module = averageShader_.handle();
    averagePipeInfo.stage.pName = "main";
    averagePipeInfo.layout = averagePipelineLayout_;
    if (vkCreateComputePipelines(vkDevice, device_.pipelineCache(), 1, &averagePipeInfo, nullptr, &averagePipeline_) != VK_SUCCESS) {
        return false;
    }

    VkComputePipelineCreateInfo sumPipeInfo{};
    sumPipeInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    sumPipeInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    sumPipeInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    sumPipeInfo.stage.module = sumShader_.handle();
    sumPipeInfo.stage.pName = "main";
    sumPipeInfo.layout = sumPipelineLayout_;
    if (vkCreateComputePipelines(vkDevice, device_.pipelineCache(), 1, &sumPipeInfo, nullptr, &sumPipeline_) != VK_SUCCESS) {
        return false;
    }

    return true;
}

std::shared_ptr<MappedBuffer> BackdropLumaPipelines::acquireResultBuffer() {
    if (!readbackPool_->buffers.empty()) {
        std::shared_ptr<MappedBuffer> reused = std::move(readbackPool_->buffers.back());
        readbackPool_->buffers.pop_back();
        return reused;
    }
    auto buffer = std::make_shared<MappedBuffer>(device_.device());
    if (buffer->create(device_.physicalDevice(), kResultBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) != VK_SUCCESS ||
        !buffer->contents()) {
        return nullptr;
    }
    return buffer;
}

void BackdropLumaPipelines::record(
    FrameEncoder &encoder,
    DescriptorArena &descriptors,
    UploadArena &uploads,
    UploadArena &scratch,
    uint32_t storageOffsetAlignment,
    const rendering::SurfaceRef &surface,
    const rendering::PixelBounds &region,
    std::function<void(float)> completion,
    std::vector<PendingBackdropLumaMeasurement> &pending
) {
    Image *sourceImage = image(surface);
    if (!sourceImage || region.width <= 0 || region.height <= 0 || !completion || !ensureInitialized()) {
        return;
    }
    const uint32_t originX = static_cast<uint32_t>(std::max<int32_t>(region.x, 0));
    const uint32_t originY = static_cast<uint32_t>(std::max<int32_t>(region.y, 0));
    const uint32_t boundsX = std::min<uint32_t>(
        static_cast<uint32_t>(std::max<int32_t>(region.x + region.width, 0)),
        sourceImage->width()
    );
    const uint32_t boundsY = std::min<uint32_t>(
        static_cast<uint32_t>(std::max<int32_t>(region.y + region.height, 0)),
        sourceImage->height()
    );
    if (boundsX <= originX || boundsY <= originY) {
        return;
    }

    const uint32_t extentX = boundsX - originX;
    const uint32_t extentY = boundsY - originY;
    const uint32_t threadsX = (extentX + 7u) / 8u;
    const uint32_t groupsX = (threadsX + 15u) / 16u;
    const uint32_t groupsY = (extentY + 15u) / 16u;
    const uint32_t groups = groupsX * groupsY;
    const uint32_t iterations = (groups + kSumThreads - 1u) / kSumThreads;
    const uint32_t alignment = std::max<uint32_t>(storageOffsetAlignment, 16u);

    const BackdropLumaUniforms uniforms{
        originX,
        originY,
        boundsX,
        boundsY,
        iterations,
        groups,
        0,
        0,
    };
    const BufferAllocation uniformData = uploads.allocate(&uniforms, sizeof(uniforms), alignment);
    const BufferAllocation partialData = scratch.allocate(static_cast<size_t>(groups) * 16u, alignment);
    std::shared_ptr<MappedBuffer> resultBuffer = acquireResultBuffer();
    if (!uniformData || !partialData || !resultBuffer) {
        readbackPool_->recycle(std::move(resultBuffer));
        return;
    }
    std::memset(resultBuffer->contents(), 0, kResultBytes);

    const VkSampler nearestSampler = device_.sampler(
        VK_FILTER_NEAREST,
        VK_FILTER_NEAREST,
        VK_SAMPLER_MIPMAP_MODE_NEAREST,
        true
    );
    const VkDescriptorSet averageSet = descriptors.allocate(averageLayout_, {
        DescriptorBinding::storageBuffer(0, uniformData),
        DescriptorBinding::combinedImageSampler(1, sourceImage->view(), nearestSampler),
        DescriptorBinding::storageBuffer(2, partialData),
    });
    const VkDescriptorSet sumSet = descriptors.allocate(sumLayout_, {
        DescriptorBinding::storageBuffer(0, uniformData),
        DescriptorBinding::storageBuffer(1, partialData),
        DescriptorBinding::storageBuffer(2, resultBuffer->handle(), 0, kResultBytes),
    });
    if (averageSet == VK_NULL_HANDLE || sumSet == VK_NULL_HANDLE) {
        readbackPool_->recycle(std::move(resultBuffer));
        return;
    }

    VkPipeline avgPipe = averagePipeline_;
    VkPipeline sumPipe = sumPipeline_;
    VkPipelineLayout avgLayout = averagePipelineLayout_;
    VkPipelineLayout sLayout = sumPipelineLayout_;
    const void *sourceRoot = sourceImage->root();
    encoder.addComputeDispatch({surface}, {}, [avgPipe, sumPipe, avgLayout, sLayout, averageSet, sumSet, groupsX, groupsY, sourceRoot](
        VkCommandBuffer cmd,
        AuditRecord *audit
    ) {
        if (audit) {
            audit->reads.push_back(sourceRoot);
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, avgPipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, avgLayout, 0, 1, &averageSet, 0, nullptr);
        vkCmdDispatch(cmd, groupsX, groupsY, 1);

        VkMemoryBarrier computeToCompute{};
        computeToCompute.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        computeToCompute.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        computeToCompute.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(
            cmd,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0,
            1,
            &computeToCompute,
            0,
            nullptr,
            0,
            nullptr
        );

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, sumPipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, sLayout, 0, 1, &sumSet, 0, nullptr);
        vkCmdDispatch(cmd, 1, 1, 1);

        VkMemoryBarrier computeToHost{};
        computeToHost.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        computeToHost.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        computeToHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(
            cmd,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_HOST_BIT,
            0,
            1,
            &computeToHost,
            0,
            nullptr,
            0,
            nullptr
        );
    });

    pending.push_back({std::move(resultBuffer), std::move(completion)});
}

void BackdropLumaPipelines::submitPending(Device &device, std::vector<PendingBackdropLumaMeasurement> &pending) {
    std::vector<PendingBackdropLumaMeasurement> submitted;
    submitted.swap(pending);
    for (auto &entry : submitted) {
        if (!entry.resultBuffer || !entry.resultBuffer->contents()) {
            continue;
        }
        ++readbackPool_->inFlight;
        std::shared_ptr<ReadbackPool> pool = readbackPool_;
        std::shared_ptr<MappedBuffer> buffer = std::move(entry.resultBuffer);
        std::function<void(float)> completion = std::move(entry.completion);
        device.retire([pool = std::move(pool), buffer = std::move(buffer), completion = std::move(completion)]() mutable {
            if (pool && pool->inFlight > 0) {
                --pool->inFlight;
            }
            float rawLuma = -1.0f;
            if (buffer && buffer->contents()) {
                float sums[4]{};
                std::memcpy(sums, buffer->contents(), sizeof(sums));
                const float alpha = sums[3];
                if (alpha > 0.0f && std::isfinite(alpha)) {
                    const double weighted =
                        0.2126 * static_cast<double>(sums[0]) +
                        0.7152 * static_cast<double>(sums[1]) +
                        0.0722 * static_cast<double>(sums[2]);
                    rawLuma = static_cast<float>(weighted / static_cast<double>(alpha));
                }
            }
            if (pool) {
                pool->recycle(std::move(buffer));
            }
            if (completion) {
                completion(rawLuma);
            }
        });
    }
}

void BackdropLumaPipelines::discardPending(std::vector<PendingBackdropLumaMeasurement> &pending) {
    for (auto &entry : pending) {
        readbackPool_->recycle(std::move(entry.resultBuffer));
    }
    pending.clear();
}

} // namespace ipr::vulkan
