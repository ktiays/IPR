//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Diagnostics/Diagnostics.h"
#include "Vulkan/DescriptorArena.h"
#include "Vulkan/Device.h"
#include "Vulkan/Image.h"
#include "Vulkan/ShaderModule.h"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#if defined(__ANDROID__)
struct ANativeWindow;
#endif

namespace ipr::vulkan {

/// Abstract destination for `LayerRenderer` frames: either an offscreen `Image` or an Android window swapchain.
class RenderOutput {
public:
    virtual ~RenderOutput() = default;

    /// Logical pixel dimensions seen by Core's `FrameBuilder` (`windowExtent`).
    virtual VkExtent2D pixelSize() const = 0;
    virtual VkFormat format() const = 0;

    /// Acquires the physical target image for the next frame; null leaves redraws pending.
    virtual std::shared_ptr<Image> acquireDrawable() = 0;

    virtual bool presentsToSwapchain() const { return false; }
    virtual bool needsPreRotation() const { return false; }
    virtual bool needsSwapchainRecreation() const { return false; }
    virtual VkSurfaceTransformFlagBitsKHR surfaceTransform() const {
        return VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    }

    /// Rotates `logicalSource` into `physicalSwapchain` and transitions `physicalSwapchain` to `PRESENT_SRC_KHR`.
    virtual bool encodePreRotation(
        VkCommandBuffer commandBuffer,
        DescriptorArena &descriptors,
        Image &logicalSource,
        Image &physicalSwapchain
    ) {
        (void)commandBuffer;
        (void)descriptors;
        (void)logicalSource;
        (void)physicalSwapchain;
        return false;
    }

    virtual Device::SubmissionOptions submissionOptions() const { return {}; }
    virtual void cancelAcquire() {}
    virtual bool present() = 0;
};

/// Fixed-size offscreen `Image` output for GPU tests and captures.
class OffscreenOutput final : public RenderOutput {
public:
    OffscreenOutput(
        Device &device,
        uint32_t width,
        uint32_t height,
        VkFormat format = VK_FORMAT_UNDEFINED
    );

    VkExtent2D pixelSize() const override { return {width_, height_}; }
    VkFormat format() const override { return format_; }
    std::shared_ptr<Image> acquireDrawable() override { return image_; }
    bool present() override { return image_ != nullptr; }

    const std::shared_ptr<Image> &image() const { return image_; }

private:
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    std::shared_ptr<Image> image_;
};

#if defined(__ANDROID__)
/// Android `ANativeWindow` swapchain output with display pre-rotation and presentation-fence or
/// successor-reacquisition swapchain retirement.
class WindowOutput final : public RenderOutput {
public:
    explicit WindowOutput(Device &device);
    ~WindowOutput() override;

    WindowOutput(const WindowOutput &) = delete;
    WindowOutput &operator=(const WindowOutput &) = delete;

    bool attachWindow(ANativeWindow *window);
    void detachWindow();
    void resize(int32_t width, int32_t height);
    bool refreshSize(bool forceRecreate = false);
    bool hasWindow() const { return window_ != nullptr; }

    VkExtent2D pixelSize() const override { return windowExtent_; }
    VkFormat format() const override { return surfaceFormat_.format; }
    std::shared_ptr<Image> acquireDrawable() override;
    bool presentsToSwapchain() const override { return true; }
    bool needsPreRotation() const override {
        return surfaceTransform_ != VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    }
    bool needsSwapchainRecreation() const override { return needsSwapchainRecreation_; }
    VkSurfaceTransformFlagBitsKHR surfaceTransform() const override { return surfaceTransform_; }
    bool encodePreRotation(
        VkCommandBuffer commandBuffer,
        DescriptorArena &descriptors,
        Image &logicalSource,
        Image &physicalSwapchain
    ) override;
    Device::SubmissionOptions submissionOptions() const override;
    void cancelAcquire() override;
    bool present() override;

private:
    struct RetiredSwapchain {
        VkSwapchainKHR swapchain = VK_NULL_HANDLE;
        std::vector<VkImageView> views;
        std::vector<VkSemaphore> renderFinishedSemaphores;
        std::vector<VkFence> presentFences;
    };

    struct RotatePipeline {
        VkRenderPass renderPass = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
    };

    bool recreateSwapchain();
    void destroySwapchainImmediate();
    void collectRetiredSwapchains(bool waitAll);
    bool ensureRotateResources();
    const RotatePipeline *rotatePipelineForFormat(VkFormat format);

    Device &device_;
    ANativeWindow *window_ = nullptr;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkSurfaceFormatKHR surfaceFormat_{VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    VkSurfaceTransformFlagBitsKHR surfaceTransform_ = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    VkExtent2D physicalExtent_{0, 0};
    VkExtent2D windowExtent_{0, 0};
    int32_t requestedWidth_ = 0;
    int32_t requestedHeight_ = 0;
    bool needsSwapchainRecreation_ = false;

    std::vector<VkImage> swapchainHandles_;
    std::vector<VkImageView> swapchainViews_;
    std::vector<std::shared_ptr<Image>> swapchainImages_;
    std::vector<VkSemaphore> renderFinishedSemaphores_;
    std::vector<VkFence> presentFences_;
    std::vector<bool> presentFenceArmed_;
    std::vector<VkSemaphore> acquireSemaphores_;
    size_t acquireSlot_ = 0;
    uint32_t acquiredIndex_ = 0;
    VkSemaphore activeAcquireSemaphore_ = VK_NULL_HANDLE;
    bool hasAcquiredImage_ = false;
    int32_t firstPresentedIndex_ = -1;
    bool currentGenerationClearedOld_ = false;
    std::vector<RetiredSwapchain> retiredSwapchains_;

    ShaderModule rotateVert_;
    ShaderModule rotateFrag_;
    VkDescriptorSetLayout rotateSetLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout rotatePipelineLayout_ = VK_NULL_HANDLE;
    std::unordered_map<uint32_t, RotatePipeline> rotatePipelines_;
    bool initializedRotate_ = false;
    bool loggedFenceMode_ = false;
    DiagnosticGate gate_;
};
#endif

} // namespace ipr::vulkan
