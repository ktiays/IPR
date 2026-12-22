//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Readback.h"
#include "Diagnostics/Diagnostics.h"
#include "Vulkan/MappedBuffer.h"
#include "Vulkan/PixelFormat.h"
#include <cstring>

namespace ipr::vulkan {

bool readImage(Device &device, Image &image, std::vector<uint8_t> &outBytes) {
    const uint32_t texelBytes = bytesPerPixel(image.format());
    if (texelBytes == 0 || image.width() == 0 || image.height() == 0) {
        return false;
    }
    if ((image.usage() & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) == 0) {
        IPR_REPORT_ERROR("VulkanReadback", "Image was not created with VK_IMAGE_USAGE_TRANSFER_SRC_BIT");
        return false;
    }

    const size_t totalBytes = size_t(image.width()) * size_t(image.height()) * size_t(texelBytes);
    MappedBuffer staging(device.device());
    if (staging.create(device.physicalDevice(), totalBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT) != VK_SUCCESS) {
        IPR_REPORT_ERROR("VulkanReadback", "Failed to allocate host readback buffer");
        return false;
    }

    const bool submitted = device.submitImmediate([&](VkCommandBuffer cmd) {
        const Image::MipState prior = image.mipState(0);
        if (prior.layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL || prior.access != VK_ACCESS_TRANSFER_READ_BIT) {
            VkImageMemoryBarrier toTransfer{};
            toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            toTransfer.srcAccessMask = prior.access;
            toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            toTransfer.oldLayout = prior.layout;
            toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toTransfer.image = image.image();
            toTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            toTransfer.subresourceRange.baseMipLevel = 0;
            toTransfer.subresourceRange.levelCount = 1;
            toTransfer.subresourceRange.baseArrayLayer = 0;
            toTransfer.subresourceRange.layerCount = 1;
            vkCmdPipelineBarrier(
                cmd,
                prior.stage,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                0,
                0,
                nullptr,
                0,
                nullptr,
                1,
                &toTransfer
            );
            image.setMipState(
                0,
                {VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT}
            );
        }

        VkBufferImageCopy region{};
        region.bufferOffset = 0;
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = 0;
        region.imageSubresource.baseArrayLayer = 0;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = {image.width(), image.height(), 1};
        vkCmdCopyImageToBuffer(
            cmd,
            image.image(),
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            staging.handle(),
            1,
            &region
        );

        VkBufferMemoryBarrier hostBarrier{};
        hostBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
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
    if (!submitted || !staging.contents()) {
        return false;
    }

    outBytes.resize(totalBytes);
    std::memcpy(outBytes.data(), staging.contents(), totalBytes);
    return true;
}

bool readImageRGBA8(Device &device, Image &image, std::vector<uint8_t> &outRGBA) {
    if (image.format() != VK_FORMAT_B8G8R8A8_UNORM && image.format() != VK_FORMAT_R8G8B8A8_UNORM) {
        return false;
    }
    if (!readImage(device, image, outRGBA)) {
        return false;
    }
    if (image.format() == VK_FORMAT_B8G8R8A8_UNORM) {
        for (size_t i = 0; i + 3 < outRGBA.size(); i += 4) {
            std::swap(outRGBA[i], outRGBA[i + 2]);
        }
    }
    return true;
}

} // namespace ipr::vulkan
