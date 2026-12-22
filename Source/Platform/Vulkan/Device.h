//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Vulkan/ImageMemoryAllocator.h"
#include <vulkan/vulkan.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ipr::vulkan {

/// Native limits and per-format optimal-tiling feature bits queried from `VkPhysicalDevice`.
struct DeviceCapabilities {
    uint32_t maxTextureDimension2D = 0;
    uint32_t minUniformBufferOffsetAlignment = 1;
    uint32_t minStorageBufferOffsetAlignment = 1;
    uint32_t optimalBufferCopyOffsetAlignment = 1;
    uint32_t optimalBufferCopyRowPitchAlignment = 1;
    uint32_t maxStorageBufferRange = 0;
    float maxSamplerAnisotropy = 1.0f;
    float timestampPeriodNS = 0.0f;
    uint32_t timestampValidBits = 0;
    bool supportsTimestamps = false;
    bool supportsDualSourceBlend = false;
    bool supportsIndependentBlend = false;
    bool supportsSamplerAnisotropy = false;
    bool supportsSurfaceMaintenance = false;
    bool supportsPresentationFences = false;
    bool supportsRasterizationOrderColorAttachmentAccess = false;
    bool supportsLazilyAllocatedMemory = false;
    std::unordered_map<uint32_t, VkFormatFeatureFlags> optimalFormatFeatures;

    VkFormatFeatureFlags optimalFeatures(VkFormat format) const;
    bool supportsFormat(VkFormat format, VkImageUsageFlags usage, bool blendedAttachment = false) const;
    bool supportsLinearFiltering(VkFormat format) const;
    bool supportsLinearBlit(VkFormat format) const;
};

/// Owns a Vulkan instance, physical device, logical device, graphics/compute queue, command pool,
/// optional Khronos validation messenger, and fence-gated resource retirement.
class Device {
public:
    struct Options {
        bool enablesValidation = false;
        bool enablesSurfaceExtensions = true;
    };

    struct SubmissionOptions {
        VkSemaphore waitSemaphore = VK_NULL_HANDLE;
        VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSemaphore signalSemaphore = VK_NULL_HANDLE;
        bool waitForCompletion = false;
    };

    static std::shared_ptr<Device> create(const Options &options);
    static std::shared_ptr<Device> create() { return create(Options{}); }

    ~Device();

    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;

    VkInstance instance() const { return instance_; }
    VkPhysicalDevice physicalDevice() const { return physicalDevice_; }
    VkDevice device() const { return device_; }
    VkQueue queue() const { return queue_; }
    uint32_t queueFamilyIndex() const { return queueFamilyIndex_; }
    VkPipelineCache pipelineCache() const { return pipelineCache_; }
    const VkPhysicalDeviceMemoryProperties &memoryProperties() const { return memoryProperties_; }
    const DeviceCapabilities &capabilities() const { return capabilities_; }
    ImageMemoryAllocator &imageMemory() { return imageMemory_; }

    VkSampler sampler(VkFilter minFilter, VkFilter magFilter, VkSamplerMipmapMode mipmapMode, bool clampToZeroMip) const;

    bool supportsSurface(VkSurfaceKHR surface) const;
    uint64_t validationIssueCount() const { return validationIssueCount_.load(); }
    bool enablesValidation() const { return enablesValidation_; }

    /// Allocates and begins a primary one-time-submit command buffer.
    VkCommandBuffer beginCommands();

    /// Ends and submits `commandBuffer`, retiring staged cleanups once its fence signals.
    uint64_t submitCommands(
        VkCommandBuffer commandBuffer,
        const SubmissionOptions &options,
        VkResult *outResult = nullptr
    );
    uint64_t submitCommands(VkCommandBuffer commandBuffer) {
        return submitCommands(commandBuffer, SubmissionOptions{}, nullptr);
    }

    /// Abandons an unsubmitted command buffer from `beginCommands()`.
    void discardCommands(VkCommandBuffer commandBuffer);

    /// Executes `record` synchronously on the queue and waits for its fence.
    bool submitImmediate(const std::function<void(VkCommandBuffer)> &record);

    /// Defers `cleanup` until the active or most recent GPU submission completes.
    void retire(std::function<void()> cleanup, uint64_t bytes = 0);

    /// Reclaims completed submissions and runs their deferred cleanups.
    void pollCompletedSubmissions();

    /// Waits for all in-flight submissions and device queues, then runs all deferred cleanups.
    bool waitUntilIdle();

    uint64_t retiredInFlightBytes() const { return retiredInFlightBytes_; }
    size_t inFlightSubmissionCount() const { return inFlight_.size(); }

    VkQueryPool acquireTimestampQueryPool(uint32_t queryCount);
    void recycleTimestampQueryPool(VkQueryPool pool, uint32_t queryCount);

private:
    struct StagedCleanup {
        std::function<void()> action;
        uint64_t bytes = 0;
    };

    struct InFlightSubmission {
        uint64_t serial = 0;
        VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        uint64_t retiredBytes = 0;
        std::vector<StagedCleanup> cleanups;
    };

    struct SamplerKey {
        VkFilter minFilter;
        VkFilter magFilter;
        VkSamplerMipmapMode mipmapMode;
        bool clampToZeroMip;

        bool operator==(const SamplerKey &) const = default;
    };

    struct SamplerKeyHash {
        size_t operator()(const SamplerKey &key) const noexcept {
            size_t hash = static_cast<size_t>(key.minFilter);
            hash = hash * 31 + static_cast<size_t>(key.magFilter);
            hash = hash * 31 + static_cast<size_t>(key.mipmapMode);
            hash = hash * 31 + static_cast<size_t>(key.clampToZeroMip);
            return hash;
        }
    };

    Device() = default;
    bool initialize(const Options &options);
    bool createSamplers();
    void runCleanups(std::vector<StagedCleanup> &cleanups);

    static VKAPI_ATTR VkBool32 VKAPI_CALL receiveValidation(
        VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT types,
        const VkDebugUtilsMessengerCallbackDataEXT *data,
        void *userData
    );

    bool enablesValidation_ = false;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t queueFamilyIndex_ = 0;
    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    VkPipelineCache pipelineCache_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memoryProperties_{};
    DeviceCapabilities capabilities_{};
    ImageMemoryAllocator imageMemory_;

    std::atomic<uint64_t> validationIssueCount_{0};
    std::mutex validationMutex_;
    std::unordered_set<std::string> validationMessages_;

    std::unordered_map<SamplerKey, VkSampler, SamplerKeyHash> samplers_;

    uint64_t nextSubmissionSerial_ = 0;
    VkCommandBuffer activeCommandBuffer_ = VK_NULL_HANDLE;
    std::vector<StagedCleanup> activeCleanups_;
    std::vector<InFlightSubmission> inFlight_;
    std::vector<VkCommandBuffer> freeCommandBuffers_;
    std::vector<VkFence> freeFences_;
    std::vector<std::pair<uint32_t, VkQueryPool>> freeTimestampPools_;
    uint64_t retiredInFlightBytes_ = 0;
    bool pollingSubmissions_ = false;
};

} // namespace ipr::vulkan
