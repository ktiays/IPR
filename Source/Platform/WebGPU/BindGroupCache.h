//
//  Created by ktiays on 2026/11/16.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGPU/Handle.h"
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <unordered_map>

namespace ipr::webgpu {

/// Reserved texture-view identifiers for static internal views not wrapped by `Texture`.
inline constexpr uint64_t kTransparentViewId = 1;
inline constexpr uint64_t kGradientNoiseViewId = 2;
inline constexpr uint64_t kPlaceholderViewId = 3;

/// Fixed-size, allocation-free key identifying a `WGPUBindGroup` by its layout, texture/mip views,
/// samplers, and upload-buffer chunk IDs + static binding sizes (paired with dynamic offsets at bind time).
struct BindGroupKey {
    uintptr_t layout = 0;
    uint64_t words[10]{};

    bool operator==(const BindGroupKey &other) const {
        return layout == other.layout && std::memcmp(words, other.words, sizeof(words)) == 0;
    }
};

struct BindGroupKeyHash {
    size_t operator()(const BindGroupKey &key) const noexcept {
        uint64_t hash = 14695981039346656037ull ^ static_cast<uint64_t>(key.layout);
        hash *= 1099511628211ull;
        for (const uint64_t word : key.words) {
            hash ^= word;
            hash *= 1099511628211ull;
        }
        hash ^= hash >> 33;
        return static_cast<size_t>(hash);
    }
};

/// Bounded, epoch-swept cache of `WGPUBindGroup` objects. Entries use monotonic texture and buffer IDs,
/// avoiding ABA collisions when resources are recycled, and idle entries expire after `kMaxIdleEpochs`
/// frames so evicted textures release their GPU memory promptly.
class BindGroupCache {
public:
    static constexpr uint64_t kMaxIdleEpochs = 8;
    static constexpr size_t kMaxEntries = 4096;

    BindGroupCache() = default;
    BindGroupCache(const BindGroupCache &) = delete;
    BindGroupCache &operator=(const BindGroupCache &) = delete;

    template <typename PopulateEntries>
    std::shared_ptr<BindGroupHandle> get(
        WGPUDevice device,
        WGPUBindGroupLayout layout,
        const BindGroupKey &key,
        PopulateEntries &&populateEntries
    ) {
        if (!device || !layout) {
            return nullptr;
        }
        const auto found = entries_.find(key);
        if (found != entries_.end()) {
            found->second.lastUsedEpoch = epoch_;
            return found->second.group;
        }
        if (entries_.size() >= kMaxEntries) {
            sweepIdle(1);
            if (entries_.size() >= kMaxEntries) {
                entries_.clear();
            }
        }
        WGPUBindGroupEntry storage[10];
        const size_t entryCount = populateEntries(storage);
        if (entryCount == 0) {
            return nullptr;
        }
        WGPUBindGroupDescriptor descriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        descriptor.layout = layout;
        descriptor.entryCount = entryCount;
        descriptor.entries = storage;
        WGPUBindGroup created = wgpuDeviceCreateBindGroup(device, &descriptor);
        if (!created) {
            return nullptr;
        }
        auto group = std::make_shared<BindGroupHandle>(created);
        entries_.emplace(key, Entry{group, epoch_});
        return group;
    }

    void endFrame() {
        ++epoch_;
        sweepIdle(kMaxIdleEpochs);
    }

    void purge() {
        entries_.clear();
    }

private:
    struct Entry {
        std::shared_ptr<BindGroupHandle> group;
        uint64_t lastUsedEpoch = 0;
    };

    void sweepIdle(uint64_t maxAge) {
        std::erase_if(entries_, [this, maxAge](const auto &item) {
            return epoch_ - item.second.lastUsedEpoch > maxAge;
        });
    }

    uint64_t epoch_ = 0;
    std::unordered_map<BindGroupKey, Entry, BindGroupKeyHash> entries_;
};

/// Rounds `count` (at least 1) up to a power-of-four bucket so dynamic-offset storage array bindings
/// reuse a small fixed set of binding sizes.
inline size_t bucketedElementCount(size_t count) {
    size_t bucket = 1;
    while (bucket < count) {
        bucket *= 4;
    }
    return bucket;
}

} // namespace ipr::webgpu
