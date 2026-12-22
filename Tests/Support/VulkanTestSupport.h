//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Support/TestSupport.h"
#include "Vulkan/Device.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/Image.h"
#include "Vulkan/MappedBuffer.h"
#include "Vulkan/PixelFormat.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace iprtest {

/// Shared Vulkan device for all test cases in a GPU test executable. Requests Khronos validation and
/// synchronization validation whenever the layer is present in `VK_LAYER_PATH`.
inline std::shared_ptr<ipr::vulkan::Device> sharedDevicePtr() {
    static std::shared_ptr<ipr::vulkan::Device> device = [] {
        const char *required = std::getenv("IPR_REQUIRE_VALIDATION_LAYERS");
        const bool mustValidate = required && required[0] == '1';
        ipr::vulkan::Device::Options options;
        options.enablesValidation = true;
        options.enablesSurfaceExtensions = false;
        std::shared_ptr<ipr::vulkan::Device> created;
        if (mustValidate) {
            created = ipr::vulkan::Device::create(options);
        } else {
            ipr::ScopedDiagnosticSink quiet([](const ipr::Diagnostic &) {});
            created = ipr::vulkan::Device::create(options);
            if (!created) {
                options.enablesValidation = false;
                created = ipr::vulkan::Device::create(options);
            }
        }
        return created;
    }();
    if (!device) {
        throw std::runtime_error("no Vulkan device");
    }
    return device;
}

inline ipr::vulkan::Device &sharedDevice() {
    return *sharedDevicePtr();
}

/// Fails the case if Khronos validation reported any warning or error since `baseline`.
inline void requireNoValidationIssues(uint64_t baseline) {
    require(
        sharedDevice().validationIssueCount() == baseline,
        "Vulkan validation reported a warning or error"
    );
}

/// Read-back bytes of one mip level of an `Image`. For 8-bit colour formats, `rgba(x, y)` normalizes
/// channel order to `{R, G, B, A}` regardless of whether the device chose `B8G8R8A8_UNORM` or `R8G8B8A8_UNORM`.
struct ReadbackContents {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bytesPerPixel = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    std::vector<uint8_t> bytes;

    const uint8_t *texel(uint32_t x, uint32_t y) const {
        return bytes.data() + (static_cast<size_t>(y) * width + x) * bytesPerPixel;
    }

    std::array<uint8_t, 4> rgba(uint32_t x, uint32_t y) const {
        const uint8_t *pixel = texel(x, y);
        if (format == VK_FORMAT_B8G8R8A8_UNORM) {
            return {pixel[2], pixel[1], pixel[0], pixel[3]};
        }
        return {pixel[0], pixel[1], pixel[2], pixel[3]};
    }
};

inline std::optional<ReadbackContents> readImageLevel(
    ipr::vulkan::Device &device,
    ipr::vulkan::Image &image,
    uint32_t mipLevel = 0
) {
    if (mipLevel >= image.mipLevelCount()) {
        return std::nullopt;
    }
    const uint32_t texelBytes = ipr::vulkan::bytesPerPixel(image.format());
    if (texelBytes == 0 || (image.usage() & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) == 0) {
        return std::nullopt;
    }
    const uint32_t levelWidth = std::max(1u, image.width() >> mipLevel);
    const uint32_t levelHeight = std::max(1u, image.height() >> mipLevel);
    const size_t totalBytes = static_cast<size_t>(levelWidth) * levelHeight * texelBytes;

    ipr::vulkan::MappedBuffer staging(device.device());
    if (staging.create(device.physicalDevice(), totalBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT) != VK_SUCCESS ||
        !staging.contents()) {
        return std::nullopt;
    }

    const bool ok = device.submitImmediate([&](VkCommandBuffer cmd) {
        ipr::vulkan::FrameEncoder::transitionImageLevels(
            cmd,
            image,
            mipLevel,
            1,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_READ_BIT,
            true
        );

        VkBufferImageCopy region{};
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = mipLevel;
        region.imageSubresource.baseArrayLayer = 0;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = {levelWidth, levelHeight, 1};
        vkCmdCopyImageToBuffer(
            cmd,
            image.image(),
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            staging.handle(),
            1,
            &region
        );

        VkBufferMemoryBarrier hostBarrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        hostBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        hostBarrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        hostBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        hostBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        hostBarrier.buffer = staging.handle();
        hostBarrier.offset = 0;
        hostBarrier.size = totalBytes;
        vkCmdPipelineBarrier(
            cmd,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_HOST_BIT,
            0,
            0,
            nullptr,
            1,
            &hostBarrier,
            0,
            nullptr
        );
    });
    if (!ok) {
        return std::nullopt;
    }

    ReadbackContents result;
    result.width = levelWidth;
    result.height = levelHeight;
    result.bytesPerPixel = texelBytes;
    result.format = image.format();
    result.bytes.resize(totalBytes);
    std::memcpy(result.bytes.data(), staging.contents(), totalBytes);
    return result;
}

inline bool writeImageLevel(
    ipr::vulkan::Device &device,
    ipr::vulkan::Image &image,
    const void *data,
    size_t byteCount,
    uint32_t mipLevel = 0
) {
    ipr::vulkan::MappedBuffer staging(device.device());
    if (staging.create(device.physicalDevice(), byteCount, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) != VK_SUCCESS ||
        !staging.contents()) {
        return false;
    }
    std::memcpy(staging.contents(), data, byteCount);
    const uint32_t levelWidth = std::max(1u, image.width() >> mipLevel);
    const uint32_t levelHeight = std::max(1u, image.height() >> mipLevel);
    return device.submitImmediate([&](VkCommandBuffer cmd) {
        ipr::vulkan::FrameEncoder::transitionImageLevels(
            cmd,
            image,
            mipLevel,
            1,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            false
        );
        VkBufferImageCopy region{};
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = mipLevel;
        region.imageSubresource.baseArrayLayer = 0;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = {levelWidth, levelHeight, 1};
        vkCmdCopyBufferToImage(
            cmd,
            staging.handle(),
            image.image(),
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1,
            &region
        );
        ipr::vulkan::FrameEncoder::transitionImageLevels(
            cmd,
            image,
            mipLevel,
            1,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT,
            true
        );
    });
}

} // namespace iprtest
