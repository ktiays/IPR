//
//  Created by ktiays on 2026/10/3.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>
#include <span>

namespace ipr::vulkan {

/// Native image storage owned by the renderer or a content rasterizer. Destroy only after submitted
/// draws finish, and before its device is destroyed. Upload storage survives until that fence.
class Texture {
public:
    ~Texture();
    Texture(const Texture &) = delete;
    Texture &operator=(const Texture &) = delete;
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    uint64_t allocatedBytes() const { return allocatedBytes_; }
    bool isOpaque() const { return opaque_; }
    uint64_t allocatedPixels() const {
        uint64_t pixels = 0;
        uint32_t width = width_;
        uint32_t height = height_;
        for (uint32_t level = 0; level < mipLevels_; ++level) {
            pixels += uint64_t(width) * height;
            width = width > 1 ? width / 2 : 1;
            height = height > 1 ? height / 2 : 1;
        }
        return pixels;
    }
    /// Called between frames after the previous submission completes.
    void releaseUploadStorage();

private:
    friend class RendererTestAccess;
    // Records transfer barriers and mip generation. Submission completion remains the owner's responsibility.
    void encodeUpload(VkCommandBuffer commandBuffer) const;
    VkResult createFramebuffer(VkRenderPass renderPass);
    VkResult createDescriptors(VkDescriptorSetLayout layout, const std::array<VkSampler, 6> &samplers);
    VkResult createStorage(
        VkPhysicalDevice physicalDevice,
        uint32_t width,
        uint32_t height,
        VkFormat format,
        VkImageUsageFlags usage,
        uint32_t mipLevels
    );
    VkResult createUploadStorage(
        VkPhysicalDevice physicalDevice,
        std::span<const uint8_t> pixels,
        size_t componentBytes,
        bool verifiesOpacity
    );
    explicit Texture(VkDevice device) : device_(device) {}
    VkDevice device_;
    VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, 6> descriptors_{};
    VkBuffer uploadBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory uploadMemory_ = VK_NULL_HANDLE;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t mipLevels_ = 1;
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    VkImageUsageFlags usage_ = 0;
    uint64_t allocatedBytes_ = 0;
    bool needsUpload_ = true;
    bool opaque_ = false;
};

} // namespace ipr::vulkan
