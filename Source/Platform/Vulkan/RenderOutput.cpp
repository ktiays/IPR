//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/RenderOutput.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/PixelFormat.h"
#include "Vulkan/Surface.h"
#include <span>

#if defined(__ANDROID__)
#include <android/native_window.h>
#include <vulkan/vulkan_android.h>
#endif

namespace ipr::vulkan {

namespace {

const uint32_t kPresentRotateVertSpv[] =
    #include "Shaders/PresentRotate.vert.inc"
    ;

const uint32_t kPresentRotateFragSpv[] =
    #include "Shaders/PresentRotate.frag.inc"
    ;

struct PresentPushConstants {
    uint32_t transform = 0;
    uint32_t dstWidth = 0;
    uint32_t dstHeight = 0;
};

} // namespace

OffscreenOutput::OffscreenOutput(
    Device &device,
    uint32_t width,
    uint32_t height,
    VkFormat format
)
    : width_(width),
      height_(height),
      format_(format != VK_FORMAT_UNDEFINED ? format : imageFormat(PixelFormat::BGRA8Unorm, device.capabilities())) {
    Image::Descriptor descriptor{};
    descriptor.width = width;
    descriptor.height = height;
    descriptor.format = format_;
    descriptor.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (device.capabilities().supportsRasterizationOrderColorAttachmentAccess) {
        descriptor.usage |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    }
    descriptor.mipLevelCount = 1;
    image_ = Image::create(device, descriptor);
}

#if defined(__ANDROID__)

WindowOutput::WindowOutput(Device &device)
    : device_(device),
      rotateVert_(device.device()),
      rotateFrag_(device.device()) {
    constexpr size_t kAcquireSlots = 4;
    acquireSemaphores_.resize(kAcquireSlots, VK_NULL_HANDLE);
    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (VkSemaphore &semaphore : acquireSemaphores_) {
        vkCreateSemaphore(device_.device(), &semInfo, nullptr, &semaphore);
    }
}

WindowOutput::~WindowOutput() {
    detachWindow();
    VkDevice vkDevice = device_.device();
    for (VkSemaphore semaphore : acquireSemaphores_) {
        if (semaphore != VK_NULL_HANDLE) {
            vkDestroySemaphore(vkDevice, semaphore, nullptr);
        }
    }
    for (auto &[key, entry] : rotatePipelines_) {
        if (entry.pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(vkDevice, entry.pipeline, nullptr);
        }
        if (entry.renderPass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(vkDevice, entry.renderPass, nullptr);
        }
    }
    if (rotatePipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, rotatePipelineLayout_, nullptr);
    }
    if (rotateSetLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, rotateSetLayout_, nullptr);
    }
}

bool WindowOutput::attachWindow(ANativeWindow *window) {
    if (window_ == window && surface_ != VK_NULL_HANDLE) {
        return true;
    }
    detachWindow();
    if (!window) {
        return false;
    }
    ANativeWindow_acquire(window);
    window_ = window;
    requestedWidth_ = ANativeWindow_getWidth(window_);
    requestedHeight_ = ANativeWindow_getHeight(window_);

    VkAndroidSurfaceCreateInfoKHR surfaceInfo{};
    surfaceInfo.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    surfaceInfo.window = window_;
    if (vkCreateAndroidSurfaceKHR(device_.instance(), &surfaceInfo, nullptr, &surface_) != VK_SUCCESS) {
        gate_.report(DiagnosticLevel::Error, "VulkanSwapchain", "Failed to create Android VkSurfaceKHR");
        ANativeWindow_release(window_);
        window_ = nullptr;
        return false;
    }
    if (!device_.supportsSurface(surface_)) {
        gate_.report(DiagnosticLevel::Error, "VulkanSwapchain", "Selected queue family does not support presentation");
        detachWindow();
        return false;
    }
    needsSwapchainRecreation_ = true;
    return recreateSwapchain();
}

void WindowOutput::detachWindow() {
    const bool hadSurface = surface_ != VK_NULL_HANDLE || window_ != nullptr;
    device_.waitUntilIdle();
    collectRetiredSwapchains(true);
    destroySwapchainImmediate();
    if (surface_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(device_.instance(), surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
    if (window_ != nullptr) {
        ANativeWindow_release(window_);
        window_ = nullptr;
    }
    physicalExtent_ = {0, 0};
    windowExtent_ = {0, 0};
    requestedWidth_ = 0;
    requestedHeight_ = 0;
    needsSwapchainRecreation_ = false;
    hasAcquiredImage_ = false;
    activeAcquireSemaphore_ = VK_NULL_HANDLE;
    if (hadSurface) {
        IPR_TRACE("VulkanSwapchain", "Surface detached");
    }
}

void WindowOutput::resize(int32_t width, int32_t height) {
    if (width <= 0 || height <= 0) {
        return;
    }
    if (width != requestedWidth_ || height != requestedHeight_) {
        requestedWidth_ = width;
        requestedHeight_ = height;
        needsSwapchainRecreation_ = true;
    }
}

bool WindowOutput::refreshSize(bool forceRecreate) {
    if (surface_ == VK_NULL_HANDLE || window_ == nullptr) {
        return false;
    }
    const int32_t width = ANativeWindow_getWidth(window_);
    const int32_t height = ANativeWindow_getHeight(window_);
    if (width <= 0 || height <= 0) {
        return false;
    }
    VkSurfaceCapabilitiesKHR liveCaps{};
    const bool hasCaps = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
        device_.physicalDevice(),
        surface_,
        &liveCaps
    ) == VK_SUCCESS;
    const auto liveExtent = hasCaps ? surfaceImageExtent(liveCaps, width, height) : std::nullopt;
    const bool unchanged = !forceRecreate &&
        swapchain_ != VK_NULL_HANDLE &&
        !needsSwapchainRecreation_ &&
        width == requestedWidth_ &&
        height == requestedHeight_ &&
        hasCaps &&
        liveCaps.currentTransform == surfaceTransform_ &&
        liveExtent &&
        liveExtent->width == physicalExtent_.width &&
        liveExtent->height == physicalExtent_.height;
    requestedWidth_ = width;
    requestedHeight_ = height;
    if (unchanged) {
        return true;
    }
    return recreateSwapchain();
}

void WindowOutput::destroySwapchainImmediate() {
    VkDevice vkDevice = device_.device();
    swapchainImages_.clear();
    swapchainHandles_.clear();
    for (VkFence fence : presentFences_) {
        if (fence != VK_NULL_HANDLE) {
            vkWaitForFences(vkDevice, 1, &fence, VK_TRUE, UINT64_MAX);
            vkDestroyFence(vkDevice, fence, nullptr);
        }
    }
    presentFences_.clear();
    presentFenceArmed_.clear();
    for (VkSemaphore semaphore : renderFinishedSemaphores_) {
        if (semaphore != VK_NULL_HANDLE) {
            vkDestroySemaphore(vkDevice, semaphore, nullptr);
        }
    }
    renderFinishedSemaphores_.clear();
    for (VkImageView view : swapchainViews_) {
        if (view != VK_NULL_HANDLE) {
            vkDestroyImageView(vkDevice, view, nullptr);
        }
    }
    swapchainViews_.clear();
    if (swapchain_ != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(vkDevice, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
    firstPresentedIndex_ = -1;
    currentGenerationClearedOld_ = false;
}

void WindowOutput::collectRetiredSwapchains(bool waitAll) {
    VkDevice vkDevice = device_.device();
    auto it = retiredSwapchains_.begin();
    while (it != retiredSwapchains_.end()) {
        bool ready = waitAll;
        if (!it->presentFences.empty()) {
            bool allSignaled = true;
            for (VkFence fence : it->presentFences) {
                if (fence == VK_NULL_HANDLE) {
                    continue;
                }
                if (waitAll) {
                    vkWaitForFences(vkDevice, 1, &fence, VK_TRUE, UINT64_MAX);
                } else if (vkGetFenceStatus(vkDevice, fence) != VK_SUCCESS) {
                    allSignaled = false;
                    break;
                }
            }
            ready = waitAll || allSignaled;
        } else if (currentGenerationClearedOld_) {
            ready = true;
        }
        if (!ready) {
            ++it;
            continue;
        }
        for (VkFence fence : it->presentFences) {
            if (fence != VK_NULL_HANDLE) {
                vkDestroyFence(vkDevice, fence, nullptr);
            }
        }
        for (VkSemaphore semaphore : it->renderFinishedSemaphores) {
            if (semaphore != VK_NULL_HANDLE) {
                vkDestroySemaphore(vkDevice, semaphore, nullptr);
            }
        }
        for (VkImageView view : it->views) {
            if (view != VK_NULL_HANDLE) {
                vkDestroyImageView(vkDevice, view, nullptr);
            }
        }
        if (it->swapchain != VK_NULL_HANDLE) {
            vkDestroySwapchainKHR(vkDevice, it->swapchain, nullptr);
        }
        it = retiredSwapchains_.erase(it);
    }
}

bool WindowOutput::recreateSwapchain() {
    if (surface_ == VK_NULL_HANDLE || window_ == nullptr) {
        return false;
    }
    const int32_t width = requestedWidth_ > 0 ? requestedWidth_ : ANativeWindow_getWidth(window_);
    const int32_t height = requestedHeight_ > 0 ? requestedHeight_ : ANativeWindow_getHeight(window_);
    if (width <= 0 || height <= 0) {
        return false;
    }

    VkSurfaceCapabilitiesKHR capabilities{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device_.physicalDevice(), surface_, &capabilities) != VK_SUCCESS) {
        return false;
    }

    uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(device_.physicalDevice(), surface_, &formatCount, nullptr);
    if (formatCount == 0) {
        return false;
    }
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(device_.physicalDevice(), surface_, &formatCount, formats.data());

    const auto chosenFormat = surfaceColorFormat(formats);
    const auto chosenExtent = surfaceImageExtent(capabilities, width, height);
    const auto chosenCount = surfaceImageCount(capabilities);
    if (!chosenFormat || !chosenExtent || !chosenCount) {
        gate_.report(DiagnosticLevel::Error, "VulkanSwapchain", "Surface capabilities or formats did not satisfy contract");
        return false;
    }

    VkCompositeAlphaFlagBitsKHR compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    const VkCompositeAlphaFlagBitsKHR candidates[] = {
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR
    };
    for (VkCompositeAlphaFlagBitsKHR bit : candidates) {
        if ((capabilities.supportedCompositeAlpha & bit) != 0) {
            compositeAlpha = bit;
            break;
        }
    }

    VkImageUsageFlags imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if ((capabilities.supportedUsageFlags & VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT) != 0 &&
        device_.capabilities().supportsRasterizationOrderColorAttachmentAccess) {
        imageUsage |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    }
    if ((capabilities.supportedUsageFlags & VK_IMAGE_USAGE_SAMPLED_BIT) != 0) {
        imageUsage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    }
    if ((capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0) {
        imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    if ((capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0) {
        imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }

    VkSwapchainKHR oldSwapchain = swapchain_;

    VkSwapchainCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = surface_;
    createInfo.minImageCount = *chosenCount;
    createInfo.imageFormat = chosenFormat->format;
    createInfo.imageColorSpace = chosenFormat->colorSpace;
    createInfo.imageExtent = *chosenExtent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = imageUsage;
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    createInfo.preTransform = capabilities.currentTransform;
    createInfo.compositeAlpha = compositeAlpha;
    createInfo.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    createInfo.clipped = VK_TRUE;
    createInfo.oldSwapchain = oldSwapchain;

    VkSwapchainKHR newSwapchain = VK_NULL_HANDLE;
    if (vkCreateSwapchainKHR(device_.device(), &createInfo, nullptr, &newSwapchain) != VK_SUCCESS) {
        gate_.report(DiagnosticLevel::Error, "VulkanSwapchain", "vkCreateSwapchainKHR failed");
        return false;
    }

    if (oldSwapchain != VK_NULL_HANDLE) {
        RetiredSwapchain retired;
        retired.swapchain = oldSwapchain;
        retired.views = std::move(swapchainViews_);
        retired.renderFinishedSemaphores = std::move(renderFinishedSemaphores_);
        for (size_t i = 0; i < presentFences_.size(); ++i) {
            if (i < presentFenceArmed_.size() && presentFenceArmed_[i]) {
                retired.presentFences.push_back(presentFences_[i]);
            } else if (presentFences_[i] != VK_NULL_HANDLE) {
                vkDestroyFence(device_.device(), presentFences_[i], nullptr);
            }
        }
        presentFences_.clear();
        presentFenceArmed_.clear();
        retiredSwapchains_.push_back(std::move(retired));
    }

    swapchain_ = newSwapchain;
    surfaceFormat_ = *chosenFormat;
    surfaceTransform_ = capabilities.currentTransform;
    physicalExtent_ = *chosenExtent;
    windowExtent_ = surfaceWindowExtent(physicalExtent_, surfaceTransform_);
    firstPresentedIndex_ = -1;
    currentGenerationClearedOld_ = false;

    uint32_t imageCount = 0;
    vkGetSwapchainImagesKHR(device_.device(), swapchain_, &imageCount, nullptr);
    swapchainHandles_.resize(imageCount);
    vkGetSwapchainImagesKHR(device_.device(), swapchain_, &imageCount, swapchainHandles_.data());

    swapchainViews_.assign(imageCount, VK_NULL_HANDLE);
    swapchainImages_.clear();
    swapchainImages_.reserve(imageCount);
    renderFinishedSemaphores_.assign(imageCount, VK_NULL_HANDLE);
    presentFences_.clear();
    presentFenceArmed_.clear();

    const bool usePresentFences = device_.capabilities().supportsPresentationFences;
    if (!loggedFenceMode_) {
        loggedFenceMode_ = true;
        if (usePresentFences) {
            IPR_TRACE("VulkanSwapchain", "Presentation fences enabled");
        } else {
            IPR_TRACE("VulkanSwapchain", "Presentation fences unavailable; retiring swapchains after successor reacquisition");
        }
    }
    if (usePresentFences) {
        presentFences_.assign(imageCount, VK_NULL_HANDLE);
        presentFenceArmed_.assign(imageCount, false);
    }

    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;

    for (uint32_t i = 0; i < imageCount; ++i) {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = swapchainHandles_[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = surfaceFormat_.format;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.baseMipLevel = 0;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount = 1;
        if (vkCreateImageView(device_.device(), &viewInfo, nullptr, &swapchainViews_[i]) != VK_SUCCESS) {
            destroySwapchainImmediate();
            return false;
        }
        vkCreateSemaphore(device_.device(), &semInfo, nullptr, &renderFinishedSemaphores_[i]);
        if (usePresentFences) {
            vkCreateFence(device_.device(), &fenceInfo, nullptr, &presentFences_[i]);
        }

        Image::Descriptor desc{};
        desc.width = physicalExtent_.width;
        desc.height = physicalExtent_.height;
        desc.format = surfaceFormat_.format;
        desc.usage = imageUsage;
        desc.mipLevelCount = 1;
        swapchainImages_.push_back(Image::wrapExternal(
            device_,
            swapchainHandles_[i],
            swapchainViews_[i],
            desc,
            VK_IMAGE_LAYOUT_UNDEFINED
        ));
    }

    needsSwapchainRecreation_ = false;
    return true;
}

std::shared_ptr<Image> WindowOutput::acquireDrawable() {
    if (surface_ == VK_NULL_HANDLE || window_ == nullptr) {
        return nullptr;
    }

    if (swapchain_ == VK_NULL_HANDLE || needsSwapchainRecreation_) {
        if (!recreateSwapchain()) {
            return nullptr;
        }
    }

    collectRetiredSwapchains(false);

    for (int attempt = 0; attempt < 2; ++attempt) {
        VkSemaphore acquireSem = acquireSemaphores_[acquireSlot_];
        uint32_t index = 0;
        const VkResult result = vkAcquireNextImageKHR(
            device_.device(),
            swapchain_,
            UINT64_MAX,
            acquireSem,
            VK_NULL_HANDLE,
            &index
        );
        if (result == VK_ERROR_OUT_OF_DATE_KHR) {
            needsSwapchainRecreation_ = true;
            if (!recreateSwapchain()) {
                return nullptr;
            }
            continue;
        }
        if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
            return nullptr;
        }
        if (result == VK_SUBOPTIMAL_KHR) {
            needsSwapchainRecreation_ = true;
        }

        acquireSlot_ = (acquireSlot_ + 1) % acquireSemaphores_.size();
        acquiredIndex_ = index;
        activeAcquireSemaphore_ = acquireSem;
        hasAcquiredImage_ = true;

        if (index < presentFences_.size() && presentFenceArmed_[index]) {
            vkWaitForFences(device_.device(), 1, &presentFences_[index], VK_TRUE, UINT64_MAX);
            vkResetFences(device_.device(), 1, &presentFences_[index]);
            presentFenceArmed_[index] = false;
        }
        if (firstPresentedIndex_ == static_cast<int32_t>(index)) {
            currentGenerationClearedOld_ = true;
            collectRetiredSwapchains(false);
        }

        std::shared_ptr<Image> drawable = swapchainImages_[index];
        drawable->setMipState(
            0,
            {
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                0
            }
        );
        return drawable;
    }
    return nullptr;
}

Device::SubmissionOptions WindowOutput::submissionOptions() const {
    Device::SubmissionOptions options{};
    if (hasAcquiredImage_) {
        options.waitSemaphore = activeAcquireSemaphore_;
        options.waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        options.signalSemaphore = renderFinishedSemaphores_[acquiredIndex_];
    }
    return options;
}

void WindowOutput::cancelAcquire() {
    hasAcquiredImage_ = false;
    activeAcquireSemaphore_ = VK_NULL_HANDLE;
}

bool WindowOutput::present() {
    if (!hasAcquiredImage_ || swapchain_ == VK_NULL_HANDLE) {
        return false;
    }

    VkSemaphore waitSemaphore = renderFinishedSemaphores_[acquiredIndex_];
    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &waitSemaphore;
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &swapchain_;
    presentInfo.pImageIndices = &acquiredIndex_;

    VkSwapchainPresentFenceInfoEXT fenceInfo{};
    VkFence presentFence = VK_NULL_HANDLE;
    if (acquiredIndex_ < presentFences_.size() && presentFences_[acquiredIndex_] != VK_NULL_HANDLE) {
        presentFence = presentFences_[acquiredIndex_];
        fenceInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT;
        fenceInfo.swapchainCount = 1;
        fenceInfo.pFences = &presentFence;
        presentInfo.pNext = &fenceInfo;
        presentFenceArmed_[acquiredIndex_] = true;
    }

    const VkResult result = vkQueuePresentKHR(device_.queue(), &presentInfo);
    hasAcquiredImage_ = false;
    activeAcquireSemaphore_ = VK_NULL_HANDLE;

    if (firstPresentedIndex_ < 0 && (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR)) {
        firstPresentedIndex_ = static_cast<int32_t>(acquiredIndex_);
    }

    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
        needsSwapchainRecreation_ = true;
        if (result == VK_ERROR_OUT_OF_DATE_KHR && presentFence != VK_NULL_HANDLE) {
            presentFenceArmed_[acquiredIndex_] = false;
        }
        return result == VK_SUBOPTIMAL_KHR;
    }
    if (result != VK_SUCCESS && presentFence != VK_NULL_HANDLE) {
        presentFenceArmed_[acquiredIndex_] = false;
    }
    return result == VK_SUCCESS;
}

bool WindowOutput::ensureRotateResources() {
    if (initializedRotate_) {
        return rotatePipelineLayout_ != VK_NULL_HANDLE;
    }
    initializedRotate_ = true;
    if (rotateVert_.create(std::span<const uint32_t>(kPresentRotateVertSpv)) != VK_SUCCESS ||
        rotateFrag_.create(std::span<const uint32_t>(kPresentRotateFragSpv)) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo setInfo{};
    setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setInfo.bindingCount = 1;
    setInfo.pBindings = &binding;
    if (vkCreateDescriptorSetLayout(device_.device(), &setInfo, nullptr, &rotateSetLayout_) != VK_SUCCESS) {
        return false;
    }

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    pushRange.offset = 0;
    pushRange.size = sizeof(PresentPushConstants);

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &rotateSetLayout_;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pushRange;
    if (vkCreatePipelineLayout(device_.device(), &layoutInfo, nullptr, &rotatePipelineLayout_) != VK_SUCCESS) {
        return false;
    }
    return true;
}

const WindowOutput::RotatePipeline *WindowOutput::rotatePipelineForFormat(VkFormat format) {
    const uint32_t key = static_cast<uint32_t>(format);
    const auto found = rotatePipelines_.find(key);
    if (found != rotatePipelines_.end()) {
        return &found->second;
    }
    if (!ensureRotateResources()) {
        return nullptr;
    }

    VkAttachmentDescription attachment{};
    attachment.format = format;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorRef{};
    colorRef.attachment = 0;
    colorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;

    VkRenderPassCreateInfo rpInfo{};
    rpInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpInfo.attachmentCount = 1;
    rpInfo.pAttachments = &attachment;
    rpInfo.subpassCount = 1;
    rpInfo.pSubpasses = &subpass;

    RotatePipeline entry{};
    if (vkCreateRenderPass(device_.device(), &rpInfo, nullptr, &entry.renderPass) != VK_SUCCESS) {
        return nullptr;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = rotateVert_.handle();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = rotateFrag_.handle();
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterization{};
    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_NONE;
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &blendAttachment;

    const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterization;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pColorBlendState = &colorBlend;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = rotatePipelineLayout_;
    pipelineInfo.renderPass = entry.renderPass;
    pipelineInfo.subpass = 0;

    if (vkCreateGraphicsPipelines(device_.device(), device_.pipelineCache(), 1, &pipelineInfo, nullptr, &entry.pipeline) !=
        VK_SUCCESS) {
        vkDestroyRenderPass(device_.device(), entry.renderPass, nullptr);
        return nullptr;
    }

    auto [inserted, _] = rotatePipelines_.emplace(key, entry);
    return &inserted->second;
}

bool WindowOutput::encodePreRotation(
    VkCommandBuffer cmd,
    DescriptorArena &descriptors,
    Image &logicalSource,
    Image &physicalSwapchain
) {
    const RotatePipeline *pipeline = rotatePipelineForFormat(physicalSwapchain.format());
    if (!pipeline) {
        return false;
    }

    FrameEncoder::transitionImageLevels(
        cmd,
        *logicalSource.root(),
        0,
        1,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_ACCESS_SHADER_READ_BIT,
        true
    );
    FrameEncoder::transitionImageLevels(
        cmd,
        *physicalSwapchain.root(),
        0,
        1,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        false
    );

    VkFramebuffer framebuffer = physicalSwapchain.framebuffer(pipeline->renderPass, 0);
    if (framebuffer == VK_NULL_HANDLE) {
        return false;
    }

    const VkSampler nearestSampler = device_.sampler(
        VK_FILTER_NEAREST,
        VK_FILTER_NEAREST,
        VK_SAMPLER_MIPMAP_MODE_NEAREST,
        true
    );
    VkDescriptorSet set = descriptors.allocate(
        rotateSetLayout_,
        {DescriptorBinding::combinedImageSampler(0, logicalSource.mipView(0), nearestSampler)}
    );
    if (set == VK_NULL_HANDLE) {
        return false;
    }

    VkRenderPassBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    beginInfo.renderPass = pipeline->renderPass;
    beginInfo.framebuffer = framebuffer;
    beginInfo.renderArea.extent = {physicalSwapchain.width(), physicalSwapchain.height()};

    vkCmdBeginRenderPass(cmd, &beginInfo, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline);
    vkCmdBindDescriptorSets(
        cmd,
        VK_PIPELINE_BIND_POINT_GRAPHICS,
        rotatePipelineLayout_,
        0,
        1,
        &set,
        0,
        nullptr
    );

    PresentPushConstants pc{};
    pc.transform = static_cast<uint32_t>(surfaceTransform_);
    pc.dstWidth = physicalSwapchain.width();
    pc.dstHeight = physicalSwapchain.height();
    vkCmdPushConstants(
        cmd,
        rotatePipelineLayout_,
        VK_SHADER_STAGE_FRAGMENT_BIT,
        0,
        sizeof(PresentPushConstants),
        &pc
    );

    VkViewport viewport{
        0.0f,
        0.0f,
        static_cast<float>(physicalSwapchain.width()),
        static_cast<float>(physicalSwapchain.height()),
        0.0f,
        1.0f
    };
    VkRect2D scissor{{0, 0}, {physicalSwapchain.width(), physicalSwapchain.height()}};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    physicalSwapchain.root()->setMipState(
        0,
        {
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
        }
    );
    FrameEncoder::transitionImageLevels(
        cmd,
        *physicalSwapchain.root(),
        0,
        1,
        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        0,
        true
    );
    return true;
}

#endif

} // namespace ipr::vulkan
