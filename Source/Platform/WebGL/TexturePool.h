//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Diagnostics/Diagnostics.h"
#include "Rendering/FrameMetrics.h"
#include "Rendering/TextureDescriptor.h"
#include "Rendering/TexturePoolStorage.h"
#include "WebGL/Device.h"
#include "WebGL/Texture.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace ipr::webgl {

/// Request flags beyond size, format and usage.
struct TexturePoolFlags {
    /// Exact size with a full mipmap chain, never substituted by an ordinary texture.
    bool mipmapped = false;
    /// Requires the allocated bucket to match the normalized requested dimensions exactly.
    bool exactSize = false;
    /// Exact requested pixel dimensions without bucket rounding or best-fit substitution.
    bool exactDimensions = false;
};

/// The usages a pooled texture is created for: every one (`webgpu::creationUsage`'s classes). A request
/// to write from shaders (`TextureUsage::ShaderWrite`) has none: WebGL 2 has no storage textures, and
/// every kernel the WebGPU backend runs is a fragment pass here.
uint8_t creationUsage(TextureFormat format, TextureUsage usage, const DeviceCapabilities &capabilities);

/// Pooled WebGL textures over the Core pool policy (`rendering::TexturePoolStorage`), as
/// `webgpu::TexturePool`. Exclusive use ends at `releaseTexture` or `endFrame`. A texture dropped from the
/// pool is deleted when its last reference goes, which is safe: the frame's GL commands have run by then
/// (`LayerRenderer::renderFrame`).
class TexturePool {
public:
    struct EndFrameStatistics {
        uint64_t evictedTextures = 0;
        uint64_t evictedBytes = 0;
        uint64_t idleBytes = 0;
    };

    explicit TexturePool(const DeviceCapabilities &capabilities);
    TexturePool(const TexturePool &) = delete;
    TexturePool &operator=(const TexturePool &) = delete;

    /// Null (reported once per format) when the context lacks the format.
    std::shared_ptr<Texture> acquireTexture(size_t width, size_t height, TextureDescriptor descriptor, TexturePoolFlags flags = {});
    std::shared_ptr<Texture> acquireTexture(
        size_t width,
        size_t height,
        TextureFormat format,
        TextureUsage usage,
        TexturePoolFlags flags = {}
    );
    bool releaseTexture(const std::shared_ptr<Texture> &texture);
    bool removeTextureForPersistentUse(const std::shared_ptr<Texture> &texture);
    bool returnTextureFromPersistentUse(const std::shared_ptr<Texture> &texture);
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
    DeviceCapabilities capabilities_;
    rendering::TexturePoolStorage<std::shared_ptr<Texture>> textures_;
    ReportedOnce<uint64_t> unsupported_;
};

} // namespace ipr::webgl
