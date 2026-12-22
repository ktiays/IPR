//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Image.h"
#include "Diagnostics/Diagnostics.h"
#include <algorithm>

namespace ipr::vulkan {

namespace {

constexpr const char *kCategory = "VulkanImage";

VkImageView createView(VkDevice device, VkImage image, VkFormat format, uint32_t baseLevel, uint32_t levelCount) {
    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.image = image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.baseMipLevel = baseLevel;
    viewInfo.subresourceRange.levelCount = levelCount;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = 1;
    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(device, &viewInfo, nullptr, &view) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return view;
}

} // namespace

Image::Image(Device &device, const Descriptor &descriptor)
    : device_(&device),
      descriptor_(descriptor),
      root_(this) {}

std::shared_ptr<Image> Image::create(Device &device, const Descriptor &descriptor) {
    if (descriptor.width == 0 || descriptor.height == 0 || descriptor.mipLevelCount == 0 ||
        descriptor.format == VK_FORMAT_UNDEFINED || descriptor.usage == 0 ||
        descriptor.width > device.capabilities().maxTextureDimension2D ||
        descriptor.height > device.capabilities().maxTextureDimension2D ||
        !device.capabilities().supportsFormat(descriptor.format, descriptor.usage)) {
        return nullptr;
    }

    VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = descriptor.format;
    imageInfo.extent = {descriptor.width, descriptor.height, 1};
    imageInfo.mipLevels = descriptor.mipLevelCount;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = descriptor.usage;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkImage vkImage = VK_NULL_HANDLE;
    if (vkCreateImage(device.device(), &imageInfo, nullptr, &vkImage) != VK_SUCCESS) {
        IPR_REPORT_ERROR(kCategory, "vkCreateImage failed");
        return nullptr;
    }

    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device.device(), vkImage, &requirements);

    ImageMemoryAllocation memoryAllocation{};
    const VkMemoryPropertyFlags preferredFlags = descriptor.lazilyAllocated
        ? VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT
        : 0;
    if (device.imageMemory().allocate(
            requirements,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
            preferredFlags,
            descriptor.lazilyAllocated,
            memoryAllocation
        ) != VK_SUCCESS) {
        vkDestroyImage(device.device(), vkImage, nullptr);
        IPR_REPORT_ERROR(kCategory, "image memory allocation failed for VkImage");
        return nullptr;
    }

    if (vkBindImageMemory(device.device(), vkImage, memoryAllocation.memory, memoryAllocation.offset) != VK_SUCCESS) {
        device.imageMemory().free(memoryAllocation);
        vkDestroyImage(device.device(), vkImage, nullptr);
        IPR_REPORT_ERROR(kCategory, "vkBindImageMemory failed");
        return nullptr;
    }

    constexpr VkImageUsageFlags kViewCompatibleUsage =
        VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_STORAGE_BIT |
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;

    VkImageView fullView = VK_NULL_HANDLE;
    std::vector<VkImageView> mipViews;
    if ((descriptor.usage & kViewCompatibleUsage) != 0) {
        fullView = createView(device.device(), vkImage, descriptor.format, 0, descriptor.mipLevelCount);
        if (fullView == VK_NULL_HANDLE) {
            device.imageMemory().free(memoryAllocation);
            vkDestroyImage(device.device(), vkImage, nullptr);
            IPR_REPORT_ERROR(kCategory, "vkCreateImageView failed");
            return nullptr;
        }

        if (descriptor.mipLevelCount > 1) {
            mipViews.reserve(descriptor.mipLevelCount);
            for (uint32_t level = 0; level < descriptor.mipLevelCount; ++level) {
                VkImageView levelView = createView(device.device(), vkImage, descriptor.format, level, 1);
                if (levelView == VK_NULL_HANDLE) {
                    for (VkImageView created : mipViews) {
                        vkDestroyImageView(device.device(), created, nullptr);
                    }
                    vkDestroyImageView(device.device(), fullView, nullptr);
                    device.imageMemory().free(memoryAllocation);
                    vkDestroyImage(device.device(), vkImage, nullptr);
                    IPR_REPORT_ERROR(kCategory, "vkCreateImageView failed for mip level");
                    return nullptr;
                }
                mipViews.push_back(levelView);
            }
        } else {
            mipViews.push_back(fullView);
        }
    }

    std::shared_ptr<Image> result(new Image(device, descriptor));
    result->image_ = vkImage;
    result->memoryAllocation_ = memoryAllocation;
    result->view_ = fullView;
    result->mipViews_ = std::move(mipViews);
    result->mipStates_.assign(descriptor.mipLevelCount, MipState{});
    result->allocatedBytes_ = requirements.size;
    result->ownsImage_ = true;
    result->ownsView_ = fullView != VK_NULL_HANDLE;
    return result;
}

std::shared_ptr<Image> Image::wrapExternal(
    Device &device,
    VkImage image,
    VkImageView view,
    const Descriptor &descriptor,
    VkImageLayout initialLayout
) {
    if (image == VK_NULL_HANDLE || view == VK_NULL_HANDLE || descriptor.width == 0 || descriptor.height == 0) {
        return nullptr;
    }
    std::shared_ptr<Image> result(new Image(device, descriptor));
    result->image_ = image;
    result->view_ = view;
    result->mipViews_.push_back(view);
    MipState state;
    state.layout = initialLayout;
    result->mipStates_.assign(std::max<uint32_t>(1u, descriptor.mipLevelCount), state);
    return result;
}

std::shared_ptr<Image> Image::leadingLevels(const std::shared_ptr<Image> &source, uint32_t mipLevelCount) {
    if (!source || mipLevelCount == 0 || mipLevelCount > source->mipLevelCount()) {
        return nullptr;
    }
    if (mipLevelCount == source->mipLevelCount()) {
        return source;
    }
    Image *root = source->root_;
    if (root->leadingLevelViews_.size() <= mipLevelCount) {
        root->leadingLevelViews_.resize(mipLevelCount + 1, VK_NULL_HANDLE);
    }
    VkImageView subsetView = root->leadingLevelViews_[mipLevelCount];
    if (subsetView == VK_NULL_HANDLE) {
        subsetView = createView(root->device_->device(), root->image_, root->descriptor_.format, 0, mipLevelCount);
        if (subsetView == VK_NULL_HANDLE) {
            IPR_REPORT_ERROR(kCategory, "vkCreateImageView failed for leadingLevels");
            return nullptr;
        }
        root->leadingLevelViews_[mipLevelCount] = subsetView;
    }
    Descriptor subset = source->descriptor_;
    subset.mipLevelCount = mipLevelCount;
    std::shared_ptr<Image> result(new Image(*source->device_, subset));
    result->image_ = source->image_;
    result->view_ = subsetView;
    result->ownsView_ = false;
    result->parent_ = source;
    result->root_ = root;
    result->allocatedBytes_ = source->allocatedBytes_;
    return result;
}

Image::~Image() {
    if (!device_ || (!ownsImage_ && !ownsView_ && framebuffers_.empty() && leadingLevelViews_.empty())) {
        return;
    }
    VkDevice vkDevice = device_->device();
    VkImageView fullView = ownsView_ ? view_ : VK_NULL_HANDLE;
    const bool ownsImage = ownsImage_;
    std::vector<VkImageView> mipViews = ownsImage ? std::move(mipViews_) : std::vector<VkImageView>{};
    std::vector<VkImageView> leadingViews = std::move(leadingLevelViews_);
    std::vector<VkFramebuffer> framebuffers;
    std::vector<std::shared_ptr<Image>> auxiliaryRefs;
    framebuffers.reserve(framebuffers_.size());
    for (CachedFramebuffer &entry : framebuffers_) {
        if (entry.handle != VK_NULL_HANDLE) {
            framebuffers.push_back(entry.handle);
        }
        if (entry.auxiliary) {
            auxiliaryRefs.push_back(std::move(entry.auxiliary));
        }
    }
    framebuffers_.clear();
    VkImage vkImage = ownsImage ? image_ : VK_NULL_HANDLE;
    const ImageMemoryAllocation memoryAllocation = ownsImage ? memoryAllocation_ : ImageMemoryAllocation{};
    ImageMemoryAllocator *allocator = ownsImage ? &device_->imageMemory() : nullptr;
    std::shared_ptr<Image> parent = std::move(parent_);
    const uint64_t bytes = ownsImage ? allocatedBytes_ : 0;

    device_->retire(
        [vkDevice,
         fullView,
         mipViews = std::move(mipViews),
         leadingViews = std::move(leadingViews),
         framebuffers = std::move(framebuffers),
         auxiliaryRefs = std::move(auxiliaryRefs),
         vkImage,
         memoryAllocation,
         allocator,
         parent = std::move(parent)]() mutable {
            for (VkFramebuffer fb : framebuffers) {
                vkDestroyFramebuffer(vkDevice, fb, nullptr);
            }
            auxiliaryRefs.clear();
            for (VkImageView leadingView : leadingViews) {
                if (leadingView != VK_NULL_HANDLE && leadingView != fullView) {
                    vkDestroyImageView(vkDevice, leadingView, nullptr);
                }
            }
            for (VkImageView levelView : mipViews) {
                if (levelView != VK_NULL_HANDLE && levelView != fullView) {
                    vkDestroyImageView(vkDevice, levelView, nullptr);
                }
            }
            if (fullView != VK_NULL_HANDLE) {
                vkDestroyImageView(vkDevice, fullView, nullptr);
            }
            if (vkImage != VK_NULL_HANDLE) {
                vkDestroyImage(vkDevice, vkImage, nullptr);
            }
            if (allocator && memoryAllocation.valid()) {
                allocator->free(memoryAllocation);
            }
            parent.reset();
        },
        bytes
    );
}

VkImageView Image::mipView(uint32_t level) const {
    if (level < root_->mipViews_.size()) {
        return root_->mipViews_[level];
    }
    return view_;
}

VkFramebuffer Image::framebuffer(
    VkRenderPass compatibleRenderPass,
    uint32_t level,
    const std::shared_ptr<Image> &auxiliary
) {
    if (!device_ || compatibleRenderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    Image *root = root_;
    const VkImageView auxView = auxiliary ? auxiliary->mipView(0) : VK_NULL_HANDLE;
    for (const CachedFramebuffer &entry : root->framebuffers_) {
        if (entry.renderPass == compatibleRenderPass && entry.level == level && entry.auxiliaryView == auxView) {
            return entry.handle;
        }
    }
    const VkImageView primaryView = root->mipView(level);
    if (primaryView == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    if (auxiliary && auxView == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    const VkImageView attachments[2] = {primaryView, auxView};
    VkFramebufferCreateInfo fbInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fbInfo.renderPass = compatibleRenderPass;
    fbInfo.attachmentCount = auxView != VK_NULL_HANDLE ? 2u : 1u;
    fbInfo.pAttachments = attachments;
    fbInfo.width = std::max(1u, root->descriptor_.width >> level);
    fbInfo.height = std::max(1u, root->descriptor_.height >> level);
    fbInfo.layers = 1;
    VkFramebuffer created = VK_NULL_HANDLE;
    if (vkCreateFramebuffer(device_->device(), &fbInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    root->framebuffers_.push_back({compatibleRenderPass, level, auxView, created, auxiliary});
    return created;
}

Image::MipState Image::mipState(uint32_t level) const {
    if (level < root_->mipStates_.size()) {
        return root_->mipStates_[level];
    }
    return {};
}

void Image::setMipState(uint32_t level, MipState state) {
    if (level < root_->mipStates_.size()) {
        root_->mipStates_[level] = state;
    }
}

void Image::setAllMipStates(MipState state) {
    for (MipState &entry : root_->mipStates_) {
        entry = state;
    }
}

} // namespace ipr::vulkan
