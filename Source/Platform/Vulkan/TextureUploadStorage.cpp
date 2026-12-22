//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Texture.h"
#include "Vulkan/DeviceMemory.h"
#include <cstring>
#include <limits>

namespace ipr::vulkan {

VkResult Texture::createUploadStorage(
    VkPhysicalDevice physicalDevice,
    std::span<const uint8_t> pixels,
    size_t componentBytes,
    bool verifiesOpacity
) {
    const size_t storageComponentBytes = format_ == VK_FORMAT_R8G8B8A8_UNORM ? 1 :
        format_ == VK_FORMAT_R16G16B16A16_UNORM ? 2 : 0;
    if (!image_ || !width_ || !height_ || uploadBuffer_ || uploadMemory_ ||
        !(usage_ & VK_IMAGE_USAGE_TRANSFER_DST_BIT) || (mipLevels_ > 1 && !(usage_ & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) ||
        (componentBytes != 1 && componentBytes != 2) || storageComponentBytes < componentBytes ||
        size_t(width_) > std::numeric_limits<size_t>::max() / 4 / storageComponentBytes / height_) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const size_t pixelCount = size_t(width_) * height_;
    const size_t pixelBytes = componentBytes * 4;
    const size_t storagePixelBytes = storageComponentBytes * 4;
    if (pixels.size() < pixelCount * pixelBytes) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer.size = pixelCount * storagePixelBytes;
    buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer candidate = VK_NULL_HANDLE;
    auto result = vkCreateBuffer(device_, &buffer, nullptr, &candidate);
    if (result != VK_SUCCESS) {
        return result;
    }
    uploadBuffer_ = candidate;
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device_, uploadBuffer_, &requirements);
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &properties);
    result = allocateDeviceMemory(device_, properties, requirements,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, uploadMemory_);
    if (result != VK_SUCCESS) {
        return result;
    }
    result = vkBindBufferMemory(device_, uploadBuffer_, uploadMemory_, 0);
    if (result != VK_SUCCESS) {
        return result;
    }
    void *mapped = nullptr;
    result = vkMapMemory(device_, uploadMemory_, 0, buffer.size, 0, &mapped);
    if (result != VK_SUCCESS) {
        return result;
    }
    // Input is premultiplied BGRA; Vulkan color images store RGBA normalized components.
    auto *bytes = static_cast<uint8_t *>(mapped);
    bool opaque = verifiesOpacity && componentBytes == 1;
    for (size_t pixel = 0; pixel < pixelCount; ++pixel) {
        opaque = opaque && pixels[pixel * pixelBytes + 3] == 255;
        constexpr size_t kChannels[] = {2, 1, 0, 3};
        for (size_t channel = 0; channel < 4; ++channel) {
            auto *destination = bytes + pixel * storagePixelBytes + channel * storageComponentBytes;
            const auto *source = pixels.data() + pixel * pixelBytes + kChannels[channel] * componentBytes;
            if (storageComponentBytes != componentBytes) {
                const uint16_t expanded = uint16_t(*source) * 257;
                std::memcpy(destination, &expanded, sizeof(expanded));
            } else {
                std::memcpy(destination, source, componentBytes);
            }
        }
    }
    vkUnmapMemory(device_, uploadMemory_);
    opaque_ = opaque;
    return VK_SUCCESS;
}

} // namespace ipr::vulkan
