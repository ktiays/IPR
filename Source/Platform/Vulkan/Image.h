//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Vulkan/Device.h"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <memory>
#include <vector>

namespace ipr::vulkan {

/// Owns or views a 2D `VkImage`, tracking per-mip layouts and retiring native handles via `Device`.
class Image {
public:
    struct Descriptor {
        uint32_t width = 0;
        uint32_t height = 0;
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkImageUsageFlags usage = 0;
        uint32_t mipLevelCount = 1;
        bool lazilyAllocated = false;
    };

    struct MipState {
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        VkAccessFlags access = 0;
    };

    static std::shared_ptr<Image> create(Device &device, const Descriptor &descriptor);

    /// Wraps an unowned swapchain `VkImage` and `VkImageView`.
    static std::shared_ptr<Image> wrapExternal(
        Device &device,
        VkImage image,
        VkImageView view,
        const Descriptor &descriptor,
        VkImageLayout initialLayout = VK_IMAGE_LAYOUT_UNDEFINED
    );

    /// Creates a subset `VkImageView` over `[0, mipLevelCount)` sharing `source->root()`'s identity.
    static std::shared_ptr<Image> leadingLevels(const std::shared_ptr<Image> &source, uint32_t mipLevelCount);

    ~Image();

    Image(const Image &) = delete;
    Image &operator=(const Image &) = delete;

    VkImage image() const { return image_; }
    VkImageView view() const { return view_; }
    VkImageView mipView(uint32_t level) const;
    VkFramebuffer framebuffer(
        VkRenderPass compatibleRenderPass,
        uint32_t level = 0,
        const std::shared_ptr<Image> &auxiliary = nullptr
    );

    Image *root() { return root_; }
    const Image *root() const { return root_; }

    uint32_t width() const { return descriptor_.width; }
    uint32_t height() const { return descriptor_.height; }
    VkFormat format() const { return descriptor_.format; }
    VkImageUsageFlags usage() const { return descriptor_.usage; }
    uint32_t mipLevelCount() const { return descriptor_.mipLevelCount; }
    uint32_t totalMipLevelCount() const { return root_->descriptor_.mipLevelCount; }
    uint64_t allocatedBytes() const { return allocatedBytes_; }

    MipState mipState(uint32_t level) const;
    void setMipState(uint32_t level, MipState state);
    void setAllMipStates(MipState state);

private:
    explicit Image(Device &device, const Descriptor &descriptor);

    struct CachedFramebuffer {
        VkRenderPass renderPass = VK_NULL_HANDLE;
        uint32_t level = 0;
        VkImageView auxiliaryView = VK_NULL_HANDLE;
        VkFramebuffer handle = VK_NULL_HANDLE;
        std::shared_ptr<Image> auxiliary;
    };

    Device *device_ = nullptr;
    Descriptor descriptor_{};
    VkImage image_ = VK_NULL_HANDLE;
    ImageMemoryAllocation memoryAllocation_{};
    VkImageView view_ = VK_NULL_HANDLE;
    std::vector<VkImageView> mipViews_;
    std::vector<VkImageView> leadingLevelViews_;
    std::vector<CachedFramebuffer> framebuffers_;
    std::vector<MipState> mipStates_;
    uint64_t allocatedBytes_ = 0;
    bool ownsImage_ = false;
    bool ownsView_ = false;
    std::shared_ptr<Image> parent_;
    Image *root_ = nullptr;
};

} // namespace ipr::vulkan
