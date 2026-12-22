//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Texture.h"
#include "Support/TestSupport.h"
#include <array>
#include <memory>
#include <bit>
#include <algorithm>
#include <cstring>

namespace {

// Each native object retains its dependencies until destruction. Invalid destruction is
// recorded rather than thrown from a Vulkan callback invoked by a C++ destructor.
enum Resource { uploadMemory, uploadBuffer, imageMemory, image, view, descriptors, framebuffer, resourceCount };
std::array<bool, resourceCount> live;
bool invalidDestruction;
VkDevice const kDevice = reinterpret_cast<VkDevice>(uintptr_t(0x100));
VkCommandBuffer const kCommandBuffer = reinterpret_cast<VkCommandBuffer>(uintptr_t(0x300));
std::array<VkImageLayout, 32> layouts;
std::array<bool, 32> written;
uint32_t uploadWidth;
uint32_t uploadHeight;
uint32_t uploadLevels;
unsigned copies;
unsigned blits;
VkResult poolResult;
VkResult descriptorResult;
unsigned descriptorWrites;
bool fieldDescriptors;
enum class ImageStep { query, create, allocate, bind, view, count };
std::array<VkResult, size_t(ImageStep::count)> imageResults;
VkImageFormatProperties imageLimits;
unsigned imageQueries;
unsigned imageCreations;
VkResult framebufferResult;
unsigned framebufferCreations;
enum class UploadStep { create, allocate, bind, map, count };
std::array<VkResult, size_t(UploadStep::count)> uploadResults;
bool allocatingUpload;
bool mappedUpload;
unsigned uploadCreations;
unsigned uploadUnmaps;
VkDeviceSize uploadBytes;
std::array<uint8_t, 256> uploadContents;
VkPhysicalDevice const kPhysicalDevice = reinterpret_cast<VkPhysicalDevice>(uintptr_t(0x700));
VkDescriptorSetLayout const kDescriptorLayout = reinterpret_cast<VkDescriptorSetLayout>(uintptr_t(0x500));
const std::array<VkSampler, 6> kSamplers{
    reinterpret_cast<VkSampler>(uintptr_t(0x600)), reinterpret_cast<VkSampler>(uintptr_t(0x601)),
    reinterpret_cast<VkSampler>(uintptr_t(0x602)), reinterpret_cast<VkSampler>(uintptr_t(0x603)),
    reinterpret_cast<VkSampler>(uintptr_t(0x604)), reinterpret_cast<VkSampler>(uintptr_t(0x605))
};

template<typename T> T handle(Resource resource) {
    return reinterpret_cast<T>(uintptr_t(resource + 1));
}

void release(VkDevice device, uintptr_t value) {
    if (!value) {
        return;
    }
    if (device != kDevice || value > resourceCount || !live[value - 1]) {
        invalidDestruction = true;
        return;
    }
    const auto resource = Resource(value - 1);
    if ((resource == uploadMemory && live[uploadBuffer]) ||
        (resource == imageMemory && live[image]) ||
        (resource == image && live[view]) ||
        (resource == view && (live[framebuffer] || live[descriptors]))) {
        invalidDestruction = true;
    }
    live[resource] = false;
}

void reset(unsigned mask) {
    invalidDestruction = false;
    poolResult = VK_SUCCESS;
    descriptorResult = VK_SUCCESS;
    descriptorWrites = 0;
    fieldDescriptors = false;
    imageResults.fill(VK_SUCCESS);
    imageLimits = {{16, 16, 1}, 5, 1, VK_SAMPLE_COUNT_1_BIT, 8192};
    imageQueries = 0;
    imageCreations = 0;
    framebufferResult = VK_SUCCESS;
    framebufferCreations = 0;
    uploadResults.fill(VK_SUCCESS);
    allocatingUpload = false;
    mappedUpload = false;
    uploadCreations = 0;
    uploadUnmaps = 0;
    uploadBytes = 0;
    uploadContents.fill(0xcd);
    for (unsigned index = 0; index < resourceCount; ++index) {
        live[index] = (mask & (1u << index)) != 0;
    }
}

void checkReleased() {
    CHECK_FALSE(invalidDestruction);
    CHECK_FALSE(mappedUpload);
    for (bool exists : live) {
        CHECK_FALSE(exists);
    }
}

} // namespace

extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties(
    VkPhysicalDevice device,
    VkFormat,
    VkImageType type,
    VkImageTiling tiling,
    VkImageUsageFlags usage,
    VkImageCreateFlags flags,
    VkImageFormatProperties *properties
) {
    CHECK_EQUAL(device, kPhysicalDevice);
    CHECK_EQUAL(type, VK_IMAGE_TYPE_2D);
    CHECK_EQUAL(tiling, VK_IMAGE_TILING_OPTIMAL);
    CHECK_EQUAL(usage, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    CHECK_EQUAL(flags, 0u);
    ++imageQueries;
    *properties = imageLimits;
    return imageResults[size_t(ImageStep::query)];
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(
    VkDevice device,
    const VkImageCreateInfo *info,
    const VkAllocationCallbacks *,
    VkImage *result
) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(info->extent.width, 8u);
    CHECK_EQUAL(info->extent.height, 4u);
    CHECK_EQUAL(info->extent.depth, 1u);
    CHECK_EQUAL(info->mipLevels, 4u);
    CHECK_EQUAL(info->arrayLayers, 1u);
    CHECK_EQUAL(info->samples, VK_SAMPLE_COUNT_1_BIT);
    CHECK_EQUAL(info->initialLayout, VK_IMAGE_LAYOUT_UNDEFINED);
    ++imageCreations;
    *result = handle<VkImage>(image);
    const auto status = imageResults[size_t(ImageStep::create)];
    live[image] = status == VK_SUCCESS;
    return status;
}

VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements(VkDevice device, VkImage source, VkMemoryRequirements *requirements) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(source, handle<VkImage>(image));
    CHECK(live[image]);
    *requirements = {4096, 256, 1};
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice device, VkPhysicalDeviceMemoryProperties *properties) {
    CHECK_EQUAL(device, kPhysicalDevice);
    *properties = {};
    properties->memoryTypeCount = 1;
    properties->memoryHeapCount = 1;
    properties->memoryTypes[0] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0};
    properties->memoryHeaps[0].size = 8192;
}

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(
    VkDevice device,
    const VkMemoryAllocateInfo *allocation,
    const VkAllocationCallbacks *,
    VkDeviceMemory *memory
) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(allocation->allocationSize, 4096u);
    CHECK_EQUAL(allocation->memoryTypeIndex, 0u);
    const auto resource = allocatingUpload ? uploadMemory : imageMemory;
    *memory = handle<VkDeviceMemory>(resource);
    const auto status = allocatingUpload ? uploadResults[size_t(UploadStep::allocate)] : imageResults[size_t(ImageStep::allocate)];
    live[resource] = status == VK_SUCCESS;
    return status;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice device, const VkBufferCreateInfo *info, const VkAllocationCallbacks *, VkBuffer *buffer) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(info->usage, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    CHECK_EQUAL(info->sharingMode, VK_SHARING_MODE_EXCLUSIVE);
    CHECK_LESS_EQUAL(info->size, uploadContents.size());
    uploadBytes = info->size;
    allocatingUpload = true;
    ++uploadCreations;
    *buffer = handle<VkBuffer>(uploadBuffer);
    const auto result = uploadResults[size_t(UploadStep::create)];
    live[uploadBuffer] = result == VK_SUCCESS;
    return result;
}

VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements(VkDevice device, VkBuffer buffer, VkMemoryRequirements *requirements) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(buffer, handle<VkBuffer>(uploadBuffer));
    CHECK(live[uploadBuffer]);
    *requirements = {4096, 256, 1};
}

VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory(VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize offset) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(buffer, handle<VkBuffer>(uploadBuffer));
    CHECK_EQUAL(memory, handle<VkDeviceMemory>(uploadMemory));
    CHECK_EQUAL(offset, 0u);
    CHECK(live[uploadBuffer]);
    CHECK(live[uploadMemory]);
    return uploadResults[size_t(UploadStep::bind)];
}

VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size, VkMemoryMapFlags flags, void **data) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(memory, handle<VkDeviceMemory>(uploadMemory));
    CHECK_EQUAL(offset, 0u);
    CHECK_EQUAL(size, uploadBytes);
    CHECK_EQUAL(flags, 0u);
    CHECK(live[uploadMemory]);
    CHECK_FALSE(mappedUpload);
    const auto result = uploadResults[size_t(UploadStep::map)];
    mappedUpload = result == VK_SUCCESS;
    *data = uploadContents.data();
    return result;
}

VKAPI_ATTR void VKAPI_CALL vkUnmapMemory(VkDevice device, VkDeviceMemory memory) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(memory, handle<VkDeviceMemory>(uploadMemory));
    CHECK(mappedUpload);
    mappedUpload = false;
    ++uploadUnmaps;
}

VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory(VkDevice device, VkImage object, VkDeviceMemory memory, VkDeviceSize offset) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(object, handle<VkImage>(image));
    CHECK_EQUAL(memory, handle<VkDeviceMemory>(imageMemory));
    CHECK_EQUAL(offset, 0u);
    CHECK(live[image]);
    CHECK(live[imageMemory]);
    return imageResults[size_t(ImageStep::bind)];
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(
    VkDevice device,
    const VkImageViewCreateInfo *info,
    const VkAllocationCallbacks *,
    VkImageView *result
) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(info->image, handle<VkImage>(image));
    CHECK_EQUAL(info->viewType, VK_IMAGE_VIEW_TYPE_2D);
    CHECK_EQUAL(info->subresourceRange.aspectMask, VK_IMAGE_ASPECT_COLOR_BIT);
    CHECK_EQUAL(info->subresourceRange.levelCount, 4u);
    CHECK_EQUAL(info->subresourceRange.layerCount, 1u);
    *result = handle<VkImageView>(view);
    const auto status = imageResults[size_t(ImageStep::view)];
    live[view] = status == VK_SUCCESS;
    return status;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorPool(
    VkDevice device,
    const VkDescriptorPoolCreateInfo *pool,
    const VkAllocationCallbacks *,
    VkDescriptorPool *result
) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(pool->maxSets, 6u);
    CHECK_EQUAL(pool->poolSizeCount, 1u);
    CHECK_EQUAL(pool->pPoolSizes->descriptorCount, 6u);
    CHECK_EQUAL(pool->pPoolSizes->type, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    *result = handle<VkDescriptorPool>(descriptors);
    live[descriptors] = poolResult == VK_SUCCESS;
    return poolResult;
}

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(
    VkDevice device,
    const VkDescriptorSetAllocateInfo *allocation,
    VkDescriptorSet *sets
) {
    CHECK_EQUAL(device, kDevice);
    CHECK(live[descriptors]);
    CHECK_EQUAL(allocation->descriptorPool, handle<VkDescriptorPool>(descriptors));
    CHECK_EQUAL(allocation->descriptorSetCount, 6u);
    for (unsigned index = 0; index < allocation->descriptorSetCount; ++index) {
        CHECK_EQUAL(allocation->pSetLayouts[index], kDescriptorLayout);
        sets[index] = reinterpret_cast<VkDescriptorSet>(uintptr_t(0x400 + index));
    }
    return descriptorResult;
}

VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(
    VkDevice device,
    uint32_t writeCount,
    const VkWriteDescriptorSet *write,
    uint32_t copyCount,
    const VkCopyDescriptorSet *
) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(writeCount, 1u);
    CHECK_EQUAL(copyCount, 0u);
    CHECK_LESS(descriptorWrites, 6u);
    CHECK_EQUAL(write->dstSet, reinterpret_cast<VkDescriptorSet>(uintptr_t(0x400 + descriptorWrites)));
    CHECK_EQUAL(write->dstBinding, 0u);
    CHECK_EQUAL(write->descriptorType, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    CHECK_EQUAL(write->descriptorCount, 1u);
    CHECK_EQUAL(write->pImageInfo->imageView, handle<VkImageView>(view));
    CHECK_EQUAL(write->pImageInfo->imageLayout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    CHECK_EQUAL(write->pImageInfo->sampler, kSamplers[fieldDescriptors ? 3 : descriptorWrites]);
    ++descriptorWrites;
}

VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier(
    VkCommandBuffer commandBuffer,
    VkPipelineStageFlags sourceStages,
    VkPipelineStageFlags destinationStages,
    VkDependencyFlags,
    uint32_t memoryCount,
    const VkMemoryBarrier *,
    uint32_t bufferCount,
    const VkBufferMemoryBarrier *,
    uint32_t imageCount,
    const VkImageMemoryBarrier *barrier
) {
    CHECK_EQUAL(commandBuffer, kCommandBuffer);
    CHECK_EQUAL(memoryCount, 0u);
    CHECK_EQUAL(bufferCount, 0u);
    CHECK_EQUAL(imageCount, 1u);
    CHECK_EQUAL(barrier->image, handle<VkImage>(image));
    CHECK_EQUAL(barrier->srcQueueFamilyIndex, VK_QUEUE_FAMILY_IGNORED);
    CHECK_EQUAL(barrier->dstQueueFamilyIndex, VK_QUEUE_FAMILY_IGNORED);
    CHECK_EQUAL(barrier->subresourceRange.aspectMask, VK_IMAGE_ASPECT_COLOR_BIT);
    CHECK_EQUAL(barrier->subresourceRange.baseArrayLayer, 0u);
    CHECK_EQUAL(barrier->subresourceRange.layerCount, 1u);
    const auto first = barrier->subresourceRange.baseMipLevel;
    const auto end = first + barrier->subresourceRange.levelCount;
    CHECK_LESS(first, end);
    CHECK_LESS_EQUAL(end, uploadLevels);
    for (uint32_t level = first; level < end; ++level) {
        CHECK_EQUAL(layouts[level], barrier->oldLayout);
        layouts[level] = barrier->newLayout;
        if (barrier->newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
            CHECK_EQUAL(barrier->oldLayout, VK_IMAGE_LAYOUT_UNDEFINED);
            CHECK_EQUAL(sourceStages, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
            CHECK_EQUAL(destinationStages, VK_PIPELINE_STAGE_TRANSFER_BIT);
            CHECK_EQUAL(barrier->dstAccessMask, VK_ACCESS_TRANSFER_WRITE_BIT);
        } else {
            CHECK(written[level]);
            CHECK_EQUAL(sourceStages, VK_PIPELINE_STAGE_TRANSFER_BIT);
            CHECK(barrier->srcAccessMask & VK_ACCESS_TRANSFER_WRITE_BIT);
            if (barrier->newLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
                CHECK_EQUAL(destinationStages, VK_PIPELINE_STAGE_TRANSFER_BIT);
                CHECK_EQUAL(barrier->dstAccessMask, VK_ACCESS_TRANSFER_READ_BIT);
            } else {
                CHECK_EQUAL(barrier->newLayout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                CHECK_EQUAL(destinationStages, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
                CHECK_EQUAL(barrier->dstAccessMask, VK_ACCESS_SHADER_READ_BIT);
            }
        }
    }
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage(
    VkCommandBuffer commandBuffer,
    VkBuffer buffer,
    VkImage target,
    VkImageLayout layout,
    uint32_t count,
    const VkBufferImageCopy *copy
) {
    CHECK_EQUAL(commandBuffer, kCommandBuffer);
    CHECK_EQUAL(buffer, handle<VkBuffer>(uploadBuffer));
    CHECK_EQUAL(target, handle<VkImage>(image));
    CHECK_EQUAL(count, 1u);
    CHECK_EQUAL(layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    CHECK_EQUAL(layouts[0], layout);
    CHECK_EQUAL(copy->imageSubresource.mipLevel, 0u);
    CHECK_EQUAL(copy->imageExtent.width, uploadWidth);
    CHECK_EQUAL(copy->imageExtent.height, uploadHeight);
    CHECK_EQUAL(copy->imageExtent.depth, 1u);
    CHECK_EQUAL(copy->bufferOffset, 0u);
    written[0] = true;
    ++copies;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBlitImage(
    VkCommandBuffer commandBuffer,
    VkImage source,
    VkImageLayout sourceLayout,
    VkImage target,
    VkImageLayout targetLayout,
    uint32_t count,
    const VkImageBlit *blit,
    VkFilter filter
) {
    CHECK_EQUAL(commandBuffer, kCommandBuffer);
    CHECK_EQUAL(source, handle<VkImage>(image));
    CHECK_EQUAL(target, source);
    CHECK_EQUAL(count, 1u);
    CHECK_EQUAL(filter, VK_FILTER_LINEAR);
    const auto previous = blit->srcSubresource.mipLevel;
    const auto next = blit->dstSubresource.mipLevel;
    CHECK_EQUAL(next, previous + 1);
    CHECK_LESS(next, uploadLevels);
    CHECK(written[previous]);
    CHECK_EQUAL(sourceLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    CHECK_EQUAL(targetLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    CHECK_EQUAL(layouts[previous], sourceLayout);
    CHECK_EQUAL(layouts[next], targetLayout);
    CHECK_EQUAL(blit->srcOffsets[1].x, int32_t(std::max(1u, uploadWidth >> previous)));
    CHECK_EQUAL(blit->srcOffsets[1].y, int32_t(std::max(1u, uploadHeight >> previous)));
    CHECK_EQUAL(blit->dstOffsets[1].x, int32_t(std::max(1u, uploadWidth >> next)));
    CHECK_EQUAL(blit->dstOffsets[1].y, int32_t(std::max(1u, uploadHeight >> next)));
    written[next] = true;
    ++blits;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice device, VkBuffer object, const VkAllocationCallbacks *) {
    release(device, reinterpret_cast<uintptr_t>(object));
}
VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice device, VkDeviceMemory object, const VkAllocationCallbacks *) {
    release(device, reinterpret_cast<uintptr_t>(object));
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo *info, const VkAllocationCallbacks *, VkFramebuffer *output) {
    CHECK_EQUAL(device, kDevice);
    CHECK_EQUAL(info->renderPass, reinterpret_cast<VkRenderPass>(uintptr_t(0x800)));
    CHECK_EQUAL(info->attachmentCount, 1u);
    CHECK_EQUAL(*info->pAttachments, handle<VkImageView>(view));
    CHECK_EQUAL(info->width, 8u);
    CHECK_EQUAL(info->height, 4u);
    CHECK_EQUAL(info->layers, 1u);
    CHECK(live[view]);
    *output = handle<VkFramebuffer>(framebuffer);
    live[framebuffer] = framebufferResult == VK_SUCCESS;
    ++framebufferCreations;
    return framebufferResult;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyFramebuffer(VkDevice device, VkFramebuffer object, const VkAllocationCallbacks *) {
    release(device, reinterpret_cast<uintptr_t>(object));
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice device, VkDescriptorPool object, const VkAllocationCallbacks *) {
    release(device, reinterpret_cast<uintptr_t>(object));
}
VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice device, VkImageView object, const VkAllocationCallbacks *) {
    release(device, reinterpret_cast<uintptr_t>(object));
}
VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice device, VkImage object, const VkAllocationCallbacks *) {
    release(device, reinterpret_cast<uintptr_t>(object));
}
}

namespace ipr::vulkan {

class RendererTestAccess {
public:
    static std::unique_ptr<Texture> texture(unsigned mask, bool pending) {
        auto texture = std::unique_ptr<Texture>(new Texture(kDevice));
        texture->needsUpload_ = pending;
        texture->usage_ = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (mask & (1u << uploadMemory)) {
            texture->uploadMemory_ = handle<VkDeviceMemory>(uploadMemory);
        }
        if (mask & (1u << uploadBuffer)) {
            texture->uploadBuffer_ = handle<VkBuffer>(uploadBuffer);
        }
        if (mask & (1u << imageMemory)) {
            texture->memory_ = handle<VkDeviceMemory>(imageMemory);
        }
        if (mask & (1u << image)) {
            texture->image_ = handle<VkImage>(image);
        }
        if (mask & (1u << view)) {
            texture->view_ = handle<VkImageView>(view);
        }
        if (mask & (1u << descriptors)) {
            texture->descriptorPool_ = handle<VkDescriptorPool>(descriptors);
        }
        if (mask & (1u << framebuffer)) {
            texture->framebuffer_ = handle<VkFramebuffer>(framebuffer);
        }
        return texture;
    }

    static VkResult createUploadStorage(Texture &texture, std::span<const uint8_t> pixels, size_t componentBytes, VkFormat format, bool verifiesOpacity = true) {
        texture.width_ = 2;
        texture.height_ = 2;
        texture.format_ = format;
        return texture.createUploadStorage(kPhysicalDevice, pixels, componentBytes, verifiesOpacity);
    }

    static VkResult createFramebuffer(Texture &texture, uint32_t levels = 1, bool attachment = true) {
        texture.width_ = 8;
        texture.height_ = 4;
        texture.mipLevels_ = levels;
        texture.usage_ = attachment ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : VK_IMAGE_USAGE_SAMPLED_BIT;
        return texture.createFramebuffer(reinterpret_cast<VkRenderPass>(uintptr_t(0x800)));
    }

    static void completeUpload(Texture &texture) {
        texture.needsUpload_ = false;
    }

    static void encodeUpload(Texture &texture) {
        texture.width_ = uploadWidth;
        texture.height_ = uploadHeight;
        texture.mipLevels_ = uploadLevels;
        texture.encodeUpload(kCommandBuffer);
    }

    static VkResult createDescriptors(Texture &texture, VkFormat format) {
        texture.format_ = format;
        return texture.createDescriptors(kDescriptorLayout, kSamplers);
    }

    static void setUsage(Texture &texture, VkImageUsageFlags usage, uint32_t levels = 1) {
        texture.usage_ = usage;
        texture.mipLevels_ = levels;
    }

    static VkResult createStorage(Texture &texture, uint32_t width = 8, uint32_t height = 4, uint32_t levels = 4) {
        return texture.createStorage(kPhysicalDevice, width, height, VK_FORMAT_R16G16B16A16_UNORM,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, levels);
    }
};

} // namespace ipr::vulkan

namespace {

void pendingUploadsKeepStorage() {
    reset((1u << resourceCount) - 1);
    auto texture = ipr::vulkan::RendererTestAccess::texture((1u << resourceCount) - 1, true);
    texture->releaseUploadStorage();
    for (bool exists : live) {
        CHECK(exists);
    }
    texture.reset();
    checkReleased();
}

void completedUploadsReleaseOnlyStaging() {
    reset((1u << resourceCount) - 1);
    auto texture = ipr::vulkan::RendererTestAccess::texture((1u << resourceCount) - 1, true);
    ipr::vulkan::RendererTestAccess::completeUpload(*texture);
    texture->releaseUploadStorage();
    texture->releaseUploadStorage();
    CHECK_FALSE(live[uploadBuffer]);
    CHECK_FALSE(live[uploadMemory]);
    for (unsigned index = imageMemory; index < resourceCount; ++index) {
        CHECK(live[index]);
    }
    texture.reset();
    checkReleased();
}

void partialCreationReleasesOwnedResources() {
    for (unsigned mask = 0; mask < (1u << resourceCount); ++mask) {
        reset(mask);
        auto texture = ipr::vulkan::RendererTestAccess::texture(mask, true);
        texture.reset();
        checkReleased();
    }
}

void uploadsMakeEveryLevelReadable() {
    for (auto extent : {std::array{1u, 1u}, std::array{8u, 8u}, std::array{1u, 9u}, std::array{9u, 1u}, std::array{9u, 5u}}) {
        for (bool mipmapped : {false, true}) {
            reset((1u << resourceCount) - 1);
            layouts.fill(VK_IMAGE_LAYOUT_UNDEFINED);
            written.fill(false);
            copies = 0;
            blits = 0;
            uploadWidth = extent[0];
            uploadHeight = extent[1];
            uploadLevels = mipmapped ? std::bit_width(std::max(uploadWidth, uploadHeight)) : 1;
            auto texture = ipr::vulkan::RendererTestAccess::texture((1u << resourceCount) - 1, true);
            ipr::vulkan::RendererTestAccess::encodeUpload(*texture);
            CHECK_EQUAL(copies, 1u);
            CHECK_EQUAL(blits, uploadLevels - 1);
            for (uint32_t level = 0; level < uploadLevels; ++level) {
                CHECK(written[level]);
                CHECK_EQUAL(layouts[level], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
            // Recording alone must not change submission ownership or release staging.
            texture->releaseUploadStorage();
            CHECK(live[uploadBuffer]);
            CHECK(live[uploadMemory]);
            texture.reset();
            checkReleased();
        }
    }
}

void descriptorFailuresReleaseOnlyOwnedPool() {
    for (bool failsPool : {false, true}) {
        const unsigned mask = (1u << imageMemory) | (1u << image) | (1u << view);
        reset(mask);
        auto texture = ipr::vulkan::RendererTestAccess::texture(mask, false);
        const auto error = failsPool ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_ERROR_OUT_OF_POOL_MEMORY;
        poolResult = failsPool ? error : VK_SUCCESS;
        descriptorResult = failsPool ? VK_SUCCESS : error;
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createDescriptors(*texture, VK_FORMAT_R8G8B8A8_UNORM), error);
        CHECK_EQUAL(descriptorWrites, 0u);
        CHECK_EQUAL(live[descriptors], !failsPool);
        texture.reset();
        checkReleased();
    }
}

void descriptorsHonorFormatFiltering() {
    for (auto format : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R32G32B32A32_SFLOAT}) {
        const unsigned mask = (1u << imageMemory) | (1u << image) | (1u << view);
        reset(mask);
        auto texture = ipr::vulkan::RendererTestAccess::texture(mask, false);
        fieldDescriptors = format == VK_FORMAT_R32G32B32A32_SFLOAT;
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createDescriptors(*texture, format), VK_SUCCESS);
        CHECK_EQUAL(descriptorWrites, 6u);
        texture.reset();
        checkReleased();
    }
}

void imageFailuresPreserveOwnership() {
    for (size_t step = 0; step < size_t(ImageStep::count); ++step) {
        reset(0);
        imageResults[step] = VK_ERROR_OUT_OF_HOST_MEMORY;
        auto texture = ipr::vulkan::RendererTestAccess::texture(0, false);
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createStorage(*texture), VK_ERROR_OUT_OF_HOST_MEMORY);
        texture.reset();
        checkReleased();
    }
    reset(0);
    auto texture = ipr::vulkan::RendererTestAccess::texture(0, false);
    CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createStorage(*texture), VK_SUCCESS);
    CHECK_EQUAL(texture->width(), 8u);
    CHECK_EQUAL(texture->height(), 4u);
    CHECK_EQUAL(texture->allocatedBytes(), 4096u);
    CHECK_EQUAL(texture->allocatedPixels(), 43u);
    texture.reset();
    checkReleased();
}

void imageRetriesPreserveOwnedStorage() {
    for (size_t step = 0; step <= size_t(ImageStep::count); ++step) {
        reset(0);
        if (step < size_t(ImageStep::count)) {
            imageResults[step] = VK_ERROR_OUT_OF_HOST_MEMORY;
        }
        auto texture = ipr::vulkan::RendererTestAccess::texture(0, false);
        const bool succeeds = step == size_t(ImageStep::count);
        CHECK_EQUAL(
            ipr::vulkan::RendererTestAccess::createStorage(*texture),
            succeeds ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY
        );
        const bool ownsImage = live[image];
        const auto queries = imageQueries;
        const auto creations = imageCreations;
        const auto resources = live;
        imageResults.fill(VK_SUCCESS);
        CHECK_EQUAL(
            ipr::vulkan::RendererTestAccess::createStorage(*texture),
            ownsImage ? VK_ERROR_INITIALIZATION_FAILED : VK_SUCCESS
        );
        if (ownsImage) {
            CHECK_EQUAL(imageQueries, queries);
            CHECK_EQUAL(imageCreations, creations);
            CHECK(live == resources);
        }
        texture.reset();
        checkReleased();
    }
}

void descriptorRetriesPreserveOwnedPool() {
    for (unsigned step = 0; step < 3; ++step) {
        const unsigned mask = (1u << imageMemory) | (1u << image) | (1u << view);
        reset(mask);
        auto texture = ipr::vulkan::RendererTestAccess::texture(mask, false);
        poolResult = step == 0 ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
        descriptorResult = step == 1 ? VK_ERROR_OUT_OF_POOL_MEMORY : VK_SUCCESS;
        const auto expected = step == 0 ? poolResult : descriptorResult;
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createDescriptors(*texture, VK_FORMAT_R8G8B8A8_UNORM), expected);
        poolResult = VK_SUCCESS;
        descriptorResult = VK_SUCCESS;
        const auto writes = descriptorWrites;
        CHECK_EQUAL(
            ipr::vulkan::RendererTestAccess::createDescriptors(*texture, VK_FORMAT_R8G8B8A8_UNORM),
            step == 0 ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED
        );
        CHECK_EQUAL(descriptorWrites, step == 0 ? 6u : writes);
        texture.reset();
        checkReleased();
    }
    reset(0);
    auto texture = ipr::vulkan::RendererTestAccess::texture(0, false);
    CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createDescriptors(*texture, VK_FORMAT_R8G8B8A8_UNORM), VK_ERROR_INITIALIZATION_FAILED);
    CHECK_FALSE(live[descriptors]);
    texture.reset();
    checkReleased();
}

void imageLimitsRejectBeforeCreation() {
    for (unsigned limit = 0; limit < 6; ++limit) {
        reset(0);
        switch (limit) {
            case 0:
                imageLimits.maxExtent.width = 7;
                break;
            case 1:
                imageLimits.maxExtent.height = 3;
                break;
            case 2:
                imageLimits.maxExtent.depth = 0;
                break;
            case 3:
                imageLimits.maxMipLevels = 3;
                break;
            case 4:
                imageLimits.maxArrayLayers = 0;
                break;
            case 5:
                imageLimits.sampleCounts = VK_SAMPLE_COUNT_4_BIT;
                break;
        }
        auto texture = ipr::vulkan::RendererTestAccess::texture(0, false);
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createStorage(*texture), VK_ERROR_FORMAT_NOT_SUPPORTED);
        CHECK_EQUAL(imageQueries, 1u);
        CHECK_EQUAL(imageCreations, 0u);
        texture.reset();
        checkReleased();
    }
    for (auto extent : {std::array{0u, 4u, 1u}, std::array{8u, 0u, 1u}, std::array{8u, 4u, 0u}, std::array{8u, 4u, 5u}}) {
        reset(0);
        auto texture = ipr::vulkan::RendererTestAccess::texture(0, false);
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createStorage(*texture, extent[0], extent[1], extent[2]), VK_ERROR_INITIALIZATION_FAILED);
        CHECK_EQUAL(imageQueries, 0u);
        CHECK_EQUAL(imageCreations, 0u);
        texture.reset();
        checkReleased();
    }
}

void uploadStorageFailuresRetainOnlyOwnedResources() {
    for (size_t step = 0; step < size_t(UploadStep::count); ++step) {
        reset(1u << image);
        uploadResults[step] = VK_ERROR_OUT_OF_HOST_MEMORY;
        auto texture = ipr::vulkan::RendererTestAccess::texture(1u << image, true);
        const std::array<uint8_t, 16> pixels{};
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createUploadStorage(*texture, pixels, 1, VK_FORMAT_R8G8B8A8_UNORM), VK_ERROR_OUT_OF_HOST_MEMORY);
        CHECK_EQUAL(uploadUnmaps, 0u);
        CHECK_FALSE(texture->isOpaque());
        texture.reset();
        checkReleased();
    }
}

void uploadStorageConvertsAndRetainsPixels() {
    for (size_t inputBytes : {1u, 2u}) {
        for (size_t outputBytes : {1u, 2u}) {
            if (inputBytes > outputBytes) {
                continue;
            }
            for (bool opaque : {false, true}) {
                reset(1u << image);
                auto texture = ipr::vulkan::RendererTestAccess::texture(1u << image, true);
                // Deliberately unaligned input proves that 16-bit conversion does not dereference uint16_t pointers.
                std::array<uint8_t, 33> source{};
                for (size_t pixel = 0; pixel < 4; ++pixel) {
                    const uint16_t channels[] = {uint16_t(11 + pixel), uint16_t(71 + pixel), uint16_t(201 + pixel), uint16_t(opaque ? 255 : 254)};
                    for (size_t channel = 0; channel < 4; ++channel) {
                        const uint16_t value = inputBytes == 1 ? channels[channel] : uint16_t(channels[channel] * 257);
                        std::memcpy(source.data() + 1 + (pixel * 4 + channel) * inputBytes, &value, inputBytes);
                    }
                }
                const auto format = outputBytes == 1 ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R16G16B16A16_UNORM;
                CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createUploadStorage(*texture, {source.data() + 1, 16 * inputBytes}, inputBytes, format), VK_SUCCESS);
                CHECK_EQUAL(uploadBytes, 16u * outputBytes);
                CHECK_EQUAL(uploadUnmaps, 1u);
                CHECK_EQUAL(texture->isOpaque(), opaque && inputBytes == 1);
                for (size_t pixel = 0; pixel < 4; ++pixel) {
                    const uint16_t channels[] = {uint16_t(201 + pixel), uint16_t(71 + pixel), uint16_t(11 + pixel), uint16_t(opaque ? 255 : 254)};
                    for (size_t channel = 0; channel < 4; ++channel) {
                        uint16_t actual = 0;
                        std::memcpy(&actual, uploadContents.data() + (pixel * 4 + channel) * outputBytes, outputBytes);
                        CHECK_EQUAL(actual, outputBytes == 1 ? channels[channel] : channels[channel] * 257);
                    }
                }
                CHECK_EQUAL(uploadContents[16 * outputBytes], 0xcdu);
                // Repeated initialization must not overwrite live staging handles.
                CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createUploadStorage(*texture, {source.data() + 1, 16 * inputBytes}, inputBytes, format), VK_ERROR_INITIALIZATION_FAILED);
                CHECK_EQUAL(uploadCreations, 1u);
                texture->releaseUploadStorage();
                CHECK(live[uploadBuffer]);
                CHECK(live[uploadMemory]);
                ipr::vulkan::RendererTestAccess::completeUpload(*texture);
                texture->releaseUploadStorage();
                texture.reset();
                checkReleased();
            }
        }
    }
}

void invalidUploadInputDoesNotAllocate() {
    for (unsigned invalid = 0; invalid < 4; ++invalid) {
        reset(1u << image);
        auto texture = ipr::vulkan::RendererTestAccess::texture(1u << image, true);
        const std::array<uint8_t, 32> pixels{};
        auto format = invalid == 0 ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
        const size_t componentBytes = invalid == 1 ? 0 : invalid == 2 ? 2 : 1;
        const size_t length = invalid == 3 ? 15 : pixels.size();
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createUploadStorage(*texture, {pixels.data(), length}, componentBytes, format), VK_ERROR_INITIALIZATION_FAILED);
        CHECK_EQUAL(uploadCreations, 0u);
        texture.reset();
        checkReleased();
    }
}

void incompatibleImageUsageRejectsNativeOperations() {
    for (unsigned operation = 0; operation < 3; ++operation) {
        constexpr unsigned kMask = (1u << image) | (1u << view);
        reset(kMask);
        auto texture = ipr::vulkan::RendererTestAccess::texture(kMask, true);
        ipr::vulkan::RendererTestAccess::setUsage(*texture,
            operation == 2 ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
            operation == 2 ? 2 : 1);
        if (operation == 0) {
            CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createDescriptors(*texture, VK_FORMAT_R8G8B8A8_UNORM), VK_ERROR_INITIALIZATION_FAILED);
            CHECK_FALSE(live[descriptors]);
            CHECK_EQUAL(descriptorWrites, 0u);
        } else {
            const std::array<uint8_t, 16> pixels{};
            CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createUploadStorage(*texture, pixels, 1, VK_FORMAT_R8G8B8A8_UNORM), VK_ERROR_INITIALIZATION_FAILED);
            CHECK_EQUAL(uploadCreations, 0u);
        }
        texture.reset();
        checkReleased();
    }
}

void framebufferCreationPreservesOwnershipAndViewContract() {
    for (auto result : {VK_SUCCESS, VK_ERROR_OUT_OF_DEVICE_MEMORY}) {
        constexpr unsigned kMask = (1u << image) | (1u << view);
        reset(kMask);
        auto texture = ipr::vulkan::RendererTestAccess::texture(kMask, false);
        framebufferResult = result;
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createFramebuffer(*texture, 1, false), VK_ERROR_INITIALIZATION_FAILED);
        CHECK_EQUAL(framebufferCreations, 0u);
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createFramebuffer(*texture, 2), VK_ERROR_INITIALIZATION_FAILED);
        CHECK_EQUAL(framebufferCreations, 0u);
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createFramebuffer(*texture), result);
        if (result == VK_SUCCESS) {
            CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createFramebuffer(*texture), VK_ERROR_INITIALIZATION_FAILED);
        }
        CHECK_EQUAL(framebufferCreations, 1u);
        texture.reset();
        checkReleased();
    }
    reset(0);
    auto texture = ipr::vulkan::RendererTestAccess::texture(0, false);
    CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createFramebuffer(*texture), VK_ERROR_INITIALIZATION_FAILED);
    CHECK_EQUAL(framebufferCreations, 0u);
    texture.reset();
    checkReleased();
}

} // namespace

int main() {
    return iprtest::runTests({
        {"Framebuffer creation preserves ownership and single-level views", framebufferCreationPreservesOwnershipAndViewContract},
        {"Image usages reject incompatible native operations", incompatibleImageUsageRejectsNativeOperations},
        {"Pending uploads retain staging", pendingUploadsKeepStorage},
        {"Completed uploads release staging once", completedUploadsReleaseOnlyStaging},
        {"Partial creation releases resources in dependency order", partialCreationReleasesOwnedResources},
        {"Upload dependencies cover every mip level", uploadsMakeEveryLevelReadable},
        {"Descriptor allocation failures preserve ownership", descriptorFailuresReleaseOnlyOwnedPool},
        {"Descriptor sampling follows storage format", descriptorsHonorFormatFiltering},
        {"Image creation failures preserve partial ownership", imageFailuresPreserveOwnership},
        {"Staging failures preserve partial ownership", uploadStorageFailuresRetainOnlyOwnedResources},
        {"Staging converts pixels and retains storage until completion", uploadStorageConvertsAndRetainsPixels},
        {"Invalid upload input cannot allocate staging", invalidUploadInputDoesNotAllocate},
        {"Image limits are checked before native creation", imageLimitsRejectBeforeCreation},
        {"Image retries preserve existing ownership", imageRetriesPreserveOwnedStorage},
        {"Descriptor retries preserve existing ownership", descriptorRetriesPreserveOwnedPool},
    });
}
