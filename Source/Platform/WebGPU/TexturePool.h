//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Diagnostics/Diagnostics.h"
#include "Rendering/FrameMetrics.h"
#include "Rendering/TextureDescriptor.h"
#include "Rendering/TexturePoolStorage.h"
#include "WebGPU/Device.h"
#include "WebGPU/Texture.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace ipr::webgpu {

/// Request flags beyond size, format and usage.
struct TexturePoolFlags {
    /// Exact size with a full mipmap chain, never substituted by an ordinary texture.
    bool mipmapped = false;
    /// Requires the allocated bucket to match the normalized requested dimensions exactly.
    bool exactSize = false;
    /// Exact requested pixel dimensions without bucket rounding or best-fit substitution.
    bool exactDimensions = false;
};

/// The usages a pooled texture is created with for a request of `usage`. WebGPU fixes usages at creation, so every texture gets every usage its pool class
/// can be asked for: copies both ways, sampling and rendering for all, as Metal folds render-target and
/// shader-read requests into one class. A shader-write request adds storage binding and keeps its own
/// class, as on Metal, so render targets elsewhere keep the device's compression. `WGPUTextureUsage_None`
/// when the format cannot be a storage texture on this device.
WGPUTextureUsage creationUsage(WGPUTextureFormat format, TextureUsage usage, const DeviceCapabilities &capabilities);

/// Pooled WebGPU textures over the Core pool policy (`rendering::TexturePoolStorage`), as
/// `metal::TexturePool` pools Metal textures. The allocation may exceed the requested size (the pool's
/// 64-texel grid, with best fit outside BGRA8Unorm); a surface reports the extent it was allocated with.
/// Exclusive use ends at `releaseTexture` or `endFrame`, regardless of references; references keep the
/// texture alive until the GPU has finished with it.
class TexturePool {
public:
    struct EndFrameStatistics {
        uint64_t evictedTextures = 0;
        uint64_t evictedBytes = 0;
        uint64_t idleBytes = 0;
        /// Textures dropped from the pool this frame; a submitted frame may still reference them.
        std::vector<std::shared_ptr<Texture>> evicted;
    };

    TexturePool(WGPUDevice device, const DeviceCapabilities &capabilities);
    TexturePool(const TexturePool &) = delete;
    TexturePool &operator=(const TexturePool &) = delete;

    /// Null (reported once per format) when the device lacks the format or the usage.
    std::shared_ptr<Texture> acquireTexture(size_t width, size_t height, TextureDescriptor descriptor, TexturePoolFlags flags = {});
    std::shared_ptr<Texture> acquireTexture(
        size_t width,
        size_t height,
        WGPUTextureFormat format,
        TextureUsage usage,
        TexturePoolFlags flags = {}
    );
    /// True when the texture was checked out of this pool and is now free.
    bool releaseTexture(const std::shared_ptr<Texture> &texture);
    /// Removes a checked-out texture from frame-end reuse; the caller keeps its reference.
    bool removeTextureForPersistentUse(const std::shared_ptr<Texture> &texture);
    /// Returns a texture `removeTextureForPersistentUse` took out as a free entry.
    bool returnTextureFromPersistentUse(const std::shared_ptr<Texture> &texture);
    /// Returns every texture, evicts stale entries and enforces the budget on the idle pool.
    EndFrameStatistics endFrame(uint64_t idleReserveBytes = 0);
    void purge();
    void setFrameMetrics(std::shared_ptr<FrameMetrics> metrics);
    /// 0 disables the budget.
    void setByteBudget(uint64_t bytes);
    uint64_t byteBudget() const { return textures_.byteBudget(); }
    uint64_t residentBytes() const;
    uint64_t inUseBytes() const;
    uint64_t peakInUseBytes() const { return textures_.peakInUseBytes(); }
    uint64_t peakResidentBytes() const { return textures_.peakResidentBytes(); }
    uint64_t budgetOverrunBytes() const { return textures_.budgetOverrunBytes(); }
    uint64_t workingSetBytes() const { return textures_.workingSetBytes(); }
    size_t totalCachedTextures() const;

private:
    WGPUDevice device_;
    DeviceCapabilities capabilities_;
    rendering::TexturePoolStorage<std::shared_ptr<Texture>> textures_;
    ReportedOnce<uint64_t> unsupported_;
};

} // namespace ipr::webgpu
