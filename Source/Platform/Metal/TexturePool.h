//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Metal/Metal.h>
#include "Rendering/FrameMetrics.h"
#include "Rendering/TextureDescriptor.h"
#include "Rendering/TexturePoolStorage.h"
#include <memory>
#include <string>
#include <vector>

namespace ipr::metal {

/// Request flags beyond size, format and usage.
struct TexturePoolFlags {
    /// Exact size, mipmapped, never substituted by an ordinary texture.
    bool mipmapped = false;
    /// Host-writable storage for `replaceRegion:`; never folded with GPU-only textures.
    bool cpuWritable = false;
    /// Exact bucket size without best-fit substitution.
    bool exactSize = false;
    /// Exact requested pixel dimensions without bucket rounding or best-fit substitution.
    bool exactDimensions = false;
};

// Pooled Metal textures over the core pool policy (`rendering::TexturePoolStorage`). The
// allocation may exceed the requested size. References retain the resource, but exclusive use
// ends at `releaseTexture` or `endFrame`, regardless of reference count. GPU-only textures use
// private storage; their usage is folded to render-target plus shader-read so equal sizes share
// entries. A byte budget bounds the idle pool at `endFrame`; see the storage policy.
class TexturePool {
public:
    struct EndFrameStatistics {
        uint64_t evictedTextures = 0;
        uint64_t evictedBytes = 0;
        uint64_t idleBytes = 0;
        /// Textures dropped from the pool this frame; a submitted frame may still retain them.
        std::vector<id<MTLTexture>> evicted;
        std::vector<uint64_t> evictedResourceBytes;
    };

    explicit TexturePool(id<MTLDevice> device);
    ~TexturePool();
    TexturePool(const TexturePool &) = delete;
    TexturePool &operator=(const TexturePool &) = delete;

    /// Nil for an unsupported core format.
    id<MTLTexture> acquireTexture(size_t width, size_t height, ipr::TextureDescriptor descriptor);
    id<MTLTexture> acquireTexture(
        size_t width,
        size_t height,
        MTLPixelFormat pixelFormat,
        MTLTextureUsage usage,
        TexturePoolFlags flags = {}
    );
    /// True when the texture was checked out of this pool and is now free.
    bool releaseTexture(id<MTLTexture> texture);
    /// Removes a checked-out texture from frame-end reuse; the caller retains its reference.
    bool removeTextureForPersistentUse(id<MTLTexture> texture);
    /// Returns a texture `removeTextureForPersistentUse` took out of the pool as a free entry once
    /// its persistent owner replaces it; nil or a texture the pool holds is ignored.
    bool returnTextureFromPersistentUse(id<MTLTexture> texture);
    /// Returns every texture, evicts stale entries and enforces the budget on the idle pool.
    EndFrameStatistics endFrame();
    void purge();
    void setFrameMetrics(std::shared_ptr<FrameMetrics> metrics);
    /// Debug aid: a released texture is cleared to magenta before it is reissued, so any read
    /// encoded after its release shows up in the output. `IPR_POISON_RELEASED=1` enables it.
    void setPoisonsReleasedTextures(bool poisons);
    bool poisonsReleasedTextures() const;
    /// 0 disables the budget.
    void setByteBudget(uint64_t bytes);
    uint64_t byteBudget() const;
    uint64_t residentBytes() const;
    uint64_t inUseBytes() const;
    uint64_t peakInUseBytes() const;
    uint64_t peakResidentBytes() const;
    uint64_t budgetOverrunBytes() const;
    uint64_t workingSetBytes() const;
    size_t totalCachedTextures() const;
    size_t totalMemoryUsage() const;
    /// One line per resident class: `format usage[flags]: count (inUse) bytes`, largest first.
    std::string describeResident() const;

private:
    struct Storage;
    std::unique_ptr<Storage> storage_;
};

} // namespace ipr::metal
