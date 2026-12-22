//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Diagnostics/Diagnostics.h"
#include "Rendering/FrameMetrics.h"
#include "Rendering/TextureDescriptor.h"
#include "Rendering/TexturePoolStorage.h"
#include "Vulkan/Device.h"
#include "Vulkan/Image.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace ipr::vulkan {

/// Request flags beyond size, format, and usage.
struct TexturePoolFlags {
    /// Exact size with a full mipmap chain, never substituted by a grid-bucketed image.
    bool mipmapped = false;
    /// Exact bucket size without best-fit substitution.
    bool exactSize = false;
    /// Exact requested pixel dimensions without bucket rounding or best-fit substitution.
    bool exactDimensions = false;
};

/// Returns the `VkImageUsageFlags` a pooled image is created with for `usage`: render-target and
/// shader-read requests fold into one class (`SAMPLED | COLOR_ATTACHMENT | TRANSFER_SRC | TRANSFER_DST`),
/// while `ShaderWrite` adds `STORAGE_BIT` in its own class so normal render targets preserve GPU
/// framebuffer compression. Returns 0 when `capabilities` lacks the format or usage.
VkImageUsageFlags creationUsage(VkFormat format, TextureUsage usage, const DeviceCapabilities &capabilities);

/// Pooled Vulkan `Image` allocations over `rendering::TexturePoolStorage`. Evicted `Image`s retire
/// their native `VkImage` and `VkDeviceMemory` handles via `Device::retire` once in-flight fences signal.
class TexturePool {
public:
    struct EndFrameStatistics {
        uint64_t evictedTextures = 0;
        uint64_t evictedBytes = 0;
        uint64_t idleBytes = 0;
        std::vector<std::shared_ptr<Image>> evicted;
    };

    explicit TexturePool(Device &device, uint64_t byteBudget = 0);
    TexturePool(const TexturePool &) = delete;
    TexturePool &operator=(const TexturePool &) = delete;

    std::shared_ptr<Image> acquireTexture(
        size_t width,
        size_t height,
        TextureDescriptor descriptor,
        TexturePoolFlags flags = {}
    );
    std::shared_ptr<Image> acquireTexture(
        size_t width,
        size_t height,
        VkFormat format,
        TextureUsage usage,
        TexturePoolFlags flags = {}
    );

    bool releaseTexture(const std::shared_ptr<Image> &image);
    bool removeTextureForPersistentUse(const std::shared_ptr<Image> &image);
    bool returnTextureFromPersistentUse(const std::shared_ptr<Image> &image);

    EndFrameStatistics endFrame(uint64_t idleReserveBytes = 0);
    void purge();

    void setFrameMetrics(std::shared_ptr<FrameMetrics> metrics);
    void setByteBudget(uint64_t bytes);
    uint64_t byteBudget() const { return textures_.byteBudget(); }
    uint64_t residentBytes() const { return textures_.residentBytes(); }
    uint64_t inUseBytes() const { return textures_.inUseBytes(); }
    uint64_t peakInUseBytes() const { return textures_.peakInUseBytes(); }
    uint64_t peakResidentBytes() const { return textures_.peakResidentBytes(); }
    uint64_t budgetOverrunBytes() const { return textures_.budgetOverrunBytes(); }
    uint64_t workingSetBytes() const { return textures_.workingSetBytes(); }
    size_t totalCachedTextures() const { return textures_.count(); }

private:
    Device &device_;
    rendering::TexturePoolStorage<std::shared_ptr<Image>> textures_;
    ReportedOnce<uint64_t> unsupported_;
};

} // namespace ipr::vulkan
