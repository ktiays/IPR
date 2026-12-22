//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/StagingUploads.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/SurfaceTable.h"
#include <algorithm>

namespace ipr::vulkan {

StagingUploads::StagingUploads(Device &device, UploadArena &arena)
    : device_(device),
      arena_(arena) {}

std::optional<StagingUploads::StagedCopy> StagingUploads::stage(
    const void *bytes,
    uint32_t width,
    uint32_t height,
    uint32_t texelBytes,
    const rendering::SurfaceRef &destination,
    uint32_t destinationX,
    uint32_t destinationY,
    uint32_t mipLevel
) {
    if (!bytes || width == 0 || height == 0 || texelBytes == 0 || !destination) {
        return std::nullopt;
    }
    const size_t byteCount = size_t(width) * size_t(height) * size_t(texelBytes);
    const size_t alignment = std::max<size_t>(
        device_.capabilities().optimalBufferCopyOffsetAlignment,
        std::max<size_t>(4, texelBytes)
    );
    const BufferAllocation slice = arena_.allocate(bytes, byteCount, alignment);
    if (!slice) {
        return std::nullopt;
    }
    StagedCopy copy;
    copy.buffer = slice;
    copy.destination = destination;
    copy.destinationX = destinationX;
    copy.destinationY = destinationY;
    copy.width = width;
    copy.height = height;
    copy.mipLevel = mipLevel;
    return copy;
}

bool StagingUploads::recordCopies(FrameEncoder &encoder, std::vector<StagedCopy> copies) {
    if (copies.empty()) {
        return true;
    }
    std::vector<rendering::SurfaceRef> writes;
    writes.reserve(copies.size());
    uint64_t totalTexels = 0;
    for (const StagedCopy &copy : copies) {
        Image *target = image(copy.destination);
        if (!target || copy.destinationX + copy.width > std::max(1u, target->width() >> copy.mipLevel) ||
            copy.destinationY + copy.height > std::max(1u, target->height() >> copy.mipLevel)) {
            return false;
        }
        writes.push_back(copy.destination);
        totalTexels += uint64_t(copy.width) * uint64_t(copy.height);
    }

    encoder.addBlitPixels(totalTexels);
    encoder.appendNativeBlit(
        {},
        writes,
        [copies = std::move(copies)](VkCommandBuffer cmd, AuditRecord *audit) {
            for (const StagedCopy &copy : copies) {
                Image *target = image(copy.destination);
                if (!target) {
                    continue;
                }
                if (copy.mipLevel > 0) {
                    FrameEncoder::transitionImageLevels(
                        cmd,
                        *target->root(),
                        copy.mipLevel,
                        1,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_ACCESS_TRANSFER_WRITE_BIT,
                        true
                    );
                }
                if (audit) {
                    audit->writes.push_back(target->root());
                }
                VkBufferImageCopy region{};
                region.bufferOffset = copy.buffer.offset;
                region.bufferRowLength = 0;
                region.bufferImageHeight = 0;
                region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                region.imageSubresource.mipLevel = copy.mipLevel;
                region.imageSubresource.baseArrayLayer = 0;
                region.imageSubresource.layerCount = 1;
                region.imageOffset = {static_cast<int32_t>(copy.destinationX), static_cast<int32_t>(copy.destinationY), 0};
                region.imageExtent = {copy.width, copy.height, 1};
                vkCmdCopyBufferToImage(
                    cmd,
                    copy.buffer.buffer,
                    target->image(),
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    1,
                    &region
                );
            }
        }
    );
    return true;
}

} // namespace ipr::vulkan
