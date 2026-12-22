//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Texture.h"
#include "Vulkan/DeviceMemory.h"
#include <algorithm>
#include <bit>

namespace ipr::vulkan {

VkResult Texture::createStorage(
    VkPhysicalDevice physicalDevice,
    uint32_t width,
    uint32_t height,
    VkFormat format,
    VkImageUsageFlags usage,
    uint32_t mipLevels
) {
    if (image_ || !width || !height || !mipLevels || mipLevels > std::bit_width(std::max(width, height))) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    // Owned renderer textures are ordinary RGBA color images with an image view. Swapchain
    // images and depth/stencil storage have different ownership and are not created here.
    if ((format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_R16G16B16A16_UNORM &&
        format != VK_FORMAT_R16G16B16A16_SFLOAT && format != VK_FORMAT_R32G32B32A32_SFLOAT) ||
        !(usage & (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT))) {
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    }
    VkImageFormatProperties limits{};
    VkResult result = vkGetPhysicalDeviceImageFormatProperties(physicalDevice, format, VK_IMAGE_TYPE_2D,
        VK_IMAGE_TILING_OPTIMAL, usage, 0, &limits);
    if (result != VK_SUCCESS) {
        return result;
    }
    if (width > limits.maxExtent.width || height > limits.maxExtent.height || !limits.maxExtent.depth ||
        mipLevels > limits.maxMipLevels || !limits.maxArrayLayers || !(limits.sampleCounts & VK_SAMPLE_COUNT_1_BIT)) {
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    }
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = format;
    image.extent = {width, height, 1};
    image.mipLevels = mipLevels;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = usage;
    image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage candidate = VK_NULL_HANDLE;
    result = vkCreateImage(device_, &image, nullptr, &candidate);
    if (result != VK_SUCCESS) {
        return result;
    }
    image_ = candidate;
    width_ = width;
    height_ = height;
    format_ = format;
    usage_ = usage;
    mipLevels_ = mipLevels;
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device_, image_, &requirements);
    allocatedBytes_ = requirements.size;
    VkPhysicalDeviceMemoryProperties memoryProperties{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memoryProperties);
    result = allocateDeviceMemory(device_, memoryProperties, requirements, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, memory_);
    if (result != VK_SUCCESS) {
        return result;
    }
    result = vkBindImageMemory(device_, image_, memory_, 0);
    if (result != VK_SUCCESS) {
        return result;
    }
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = image_;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 1};
    VkImageView candidateView = VK_NULL_HANDLE;
    result = vkCreateImageView(device_, &view, nullptr, &candidateView);
    if (result == VK_SUCCESS) {
        view_ = candidateView;
    }
    return result;
}

} // namespace ipr::vulkan
