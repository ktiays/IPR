//
//  Created by ktiays on 2026/12/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/ImageMemoryAllocator.h"
#include <algorithm>
#include <limits>

namespace ipr::vulkan {

namespace {

constexpr VkDeviceSize kMinimumImageAlignment = 4096;
constexpr VkDeviceSize kInitialSlabSize = 8u * 1024u * 1024u;
constexpr VkDeviceSize kDefaultSlabSize = 16u * 1024u * 1024u;
constexpr VkDeviceSize kSlabSizeStep = 4u * 1024u * 1024u;
constexpr VkDeviceSize kMaxSuballocatedSize = 8u * 1024u * 1024u;
constexpr VkDeviceSize kMaxWarmEmptyBytesPerType = 64u * 1024u * 1024u;
constexpr VkMemoryPropertyFlags kUnsupportedMemoryFlags =
    VK_MEMORY_PROPERTY_PROTECTED_BIT | VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD;

VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize alignment) {
    if (alignment <= 1) {
        return value;
    }
    const VkDeviceSize remainder = value % alignment;
    return remainder == 0 ? value : (value + (alignment - remainder));
}

bool memoryTypeEligible(
    const VkPhysicalDeviceMemoryProperties &properties,
    uint32_t typeIndex,
    uint32_t memoryTypeBits,
    VkMemoryPropertyFlags flags
) {
    if ((memoryTypeBits & (1u << typeIndex)) == 0) {
        return false;
    }
    const VkMemoryPropertyFlags typeFlags = properties.memoryTypes[typeIndex].propertyFlags;
    return (typeFlags & flags) == flags && (typeFlags & kUnsupportedMemoryFlags) == 0;
}

} // namespace

ImageMemoryAllocator::~ImageMemoryAllocator() {
    destroy();
}

void ImageMemoryAllocator::initialize(VkDevice device, const VkPhysicalDeviceMemoryProperties &properties) {
    std::lock_guard<std::mutex> lock(mutex_);
    device_ = device;
    properties_ = properties;
}

void ImageMemoryAllocator::destroy() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ != VK_NULL_HANDLE) {
        for (const Slab &slab : slabs_) {
            if (slab.memory != VK_NULL_HANDLE) {
                vkFreeMemory(device_, slab.memory, nullptr);
            }
        }
    }
    slabs_.clear();
    device_ = VK_NULL_HANDLE;
}

void ImageMemoryAllocator::trimEmptySlabs() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    for (auto it = slabs_.begin(); it != slabs_.end();) {
        if (it->activeAllocations == 0) {
            if (it->memory != VK_NULL_HANDLE) {
                vkFreeMemory(device_, it->memory, nullptr);
            }
            it = slabs_.erase(it);
        } else {
            ++it;
        }
    }
}

bool ImageMemoryAllocator::trySuballocateFromSlabs(
    const VkMemoryRequirements &requirements,
    VkMemoryPropertyFlags flags,
    VkDeviceSize alignment,
    ImageMemoryAllocation &outAllocation
) {
    Slab *bestSlab = nullptr;
    size_t bestRangeIndex = 0;
    VkDeviceSize bestAlignedOffset = 0;
    VkDeviceSize bestWaste = std::numeric_limits<VkDeviceSize>::max();

    for (Slab &slab : slabs_) {
        if (!memoryTypeEligible(properties_, slab.memoryTypeIndex, requirements.memoryTypeBits, flags)) {
            continue;
        }
        for (size_t index = 0; index < slab.freeRanges.size(); ++index) {
            const FreeRange &range = slab.freeRanges[index];
            const VkDeviceSize alignedOffset = alignUp(range.offset, alignment);
            if (alignedOffset < range.offset) {
                continue;
            }
            const VkDeviceSize padding = alignedOffset - range.offset;
            if (padding > range.size || (range.size - padding) < requirements.size) {
                continue;
            }
            const VkDeviceSize waste = range.size - requirements.size;
            if (!bestSlab || waste < bestWaste) {
                bestSlab = &slab;
                bestRangeIndex = index;
                bestAlignedOffset = alignedOffset;
                bestWaste = waste;
            }
        }
    }

    if (!bestSlab) {
        return false;
    }

    const FreeRange chosen = bestSlab->freeRanges[bestRangeIndex];
    const VkDeviceSize prefixSize = bestAlignedOffset - chosen.offset;
    const VkDeviceSize allocEnd = bestAlignedOffset + requirements.size;
    const VkDeviceSize rangeEnd = chosen.offset + chosen.size;
    const VkDeviceSize suffixSize = rangeEnd - allocEnd;

    if (prefixSize > 0 && suffixSize > 0) {
        bestSlab->freeRanges[bestRangeIndex] = {chosen.offset, prefixSize};
        bestSlab->freeRanges.insert(
            bestSlab->freeRanges.begin() + static_cast<ptrdiff_t>(bestRangeIndex + 1),
            FreeRange{allocEnd, suffixSize}
        );
    } else if (prefixSize > 0) {
        bestSlab->freeRanges[bestRangeIndex] = {chosen.offset, prefixSize};
    } else if (suffixSize > 0) {
        bestSlab->freeRanges[bestRangeIndex] = {allocEnd, suffixSize};
    } else {
        bestSlab->freeRanges.erase(bestSlab->freeRanges.begin() + static_cast<ptrdiff_t>(bestRangeIndex));
    }

    ++bestSlab->activeAllocations;
    outAllocation.memory = bestSlab->memory;
    outAllocation.offset = bestAlignedOffset;
    outAllocation.size = requirements.size;
    outAllocation.memoryTypeIndex = bestSlab->memoryTypeIndex;
    outAllocation.slabId = bestSlab->id;
    return true;
}

VkResult ImageMemoryAllocator::allocateFromMemoryTypes(
    const VkMemoryRequirements &requirements,
    VkMemoryPropertyFlags flags,
    VkDeviceSize alignment,
    bool dedicated,
    ImageMemoryAllocation &outAllocation
) {
    if (!dedicated && trySuballocateFromSlabs(requirements, flags, alignment, outAllocation)) {
        return VK_SUCCESS;
    }

    VkResult lastResult = VK_ERROR_FEATURE_NOT_PRESENT;
    for (uint32_t typeIndex = 0; typeIndex < properties_.memoryTypeCount; ++typeIndex) {
        if (!memoryTypeEligible(properties_, typeIndex, requirements.memoryTypeBits, flags)) {
            continue;
        }
        const uint32_t heapIndex = properties_.memoryTypes[typeIndex].heapIndex;
        const VkDeviceSize heapSize = properties_.memoryHeaps[heapIndex].size;
        lastResult = VK_ERROR_OUT_OF_DEVICE_MEMORY;
        if (requirements.size > heapSize) {
            continue;
        }

        if (!dedicated) {
            VkDeviceSize slabSize = requirements.size;
            if (requirements.size <= kMaxSuballocatedSize) {
                bool hasExistingSlab = false;
                for (const Slab &slab : slabs_) {
                    if (slab.memoryTypeIndex == typeIndex) {
                        hasExistingSlab = true;
                        break;
                    }
                }
                const VkDeviceSize baseSlabSize = hasExistingSlab ? kDefaultSlabSize : kInitialSlabSize;
                slabSize = std::max(baseSlabSize, alignUp(requirements.size, kSlabSizeStep));
                slabSize = std::min(slabSize, kDefaultSlabSize);
                if (heapSize > 0) {
                    const VkDeviceSize heapCap = std::max(requirements.size, heapSize / 8u);
                    slabSize = std::min(slabSize, heapCap);
                }
                if (slabSize < requirements.size) {
                    slabSize = requirements.size;
                }
            }

            VkMemoryAllocateInfo slabInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            slabInfo.allocationSize = slabSize;
            slabInfo.memoryTypeIndex = typeIndex;
            VkDeviceMemory slabMemory = VK_NULL_HANDLE;
            lastResult = vkAllocateMemory(device_, &slabInfo, nullptr, &slabMemory);
            if (lastResult == VK_SUCCESS) {
                Slab slab;
                slab.id = nextSlabId_++;
                slab.memoryTypeIndex = typeIndex;
                slab.memory = slabMemory;
                slab.size = slabSize;
                slab.activeAllocations = 1;
                if (slabSize > requirements.size) {
                    slab.freeRanges.push_back({requirements.size, slabSize - requirements.size});
                }
                slabs_.push_back(std::move(slab));
                outAllocation.memory = slabMemory;
                outAllocation.offset = 0;
                outAllocation.size = requirements.size;
                outAllocation.memoryTypeIndex = typeIndex;
                outAllocation.slabId = slabs_.back().id;
                return VK_SUCCESS;
            }
            if (lastResult != VK_ERROR_OUT_OF_DEVICE_MEMORY) {
                return lastResult;
            }
            if (slabSize == requirements.size) {
                continue;
            }
        }

        // Dedicated allocation for oversized, lazily-allocated, or slab-OOM fallback requests.
        VkMemoryAllocateInfo allocInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocInfo.allocationSize = requirements.size;
        allocInfo.memoryTypeIndex = typeIndex;
        VkDeviceMemory dedicatedMemory = VK_NULL_HANDLE;
        lastResult = vkAllocateMemory(device_, &allocInfo, nullptr, &dedicatedMemory);
        if (lastResult == VK_SUCCESS) {
            outAllocation.memory = dedicatedMemory;
            outAllocation.offset = 0;
            outAllocation.size = requirements.size;
            outAllocation.memoryTypeIndex = typeIndex;
            outAllocation.slabId = 0;
            return VK_SUCCESS;
        }
        if (lastResult != VK_ERROR_OUT_OF_DEVICE_MEMORY) {
            return lastResult;
        }
    }
    return lastResult;
}

VkResult ImageMemoryAllocator::allocate(
    const VkMemoryRequirements &requirements,
    VkMemoryPropertyFlags requiredFlags,
    VkMemoryPropertyFlags preferredFlags,
    bool dedicatedPreferred,
    ImageMemoryAllocation &outAllocation
) {
    outAllocation = {};
    if (device_ == VK_NULL_HANDLE || requirements.size == 0) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }

    const VkDeviceSize alignment = std::max(requirements.alignment, kMinimumImageAlignment);
    std::lock_guard<std::mutex> lock(mutex_);

    const VkMemoryPropertyFlags combinedPreferred = requiredFlags | preferredFlags;
    if (combinedPreferred != requiredFlags) {
        const VkResult preferredResult = allocateFromMemoryTypes(
            requirements,
            combinedPreferred,
            alignment,
            dedicatedPreferred,
            outAllocation
        );
        if (preferredResult == VK_SUCCESS) {
            return VK_SUCCESS;
        }
    }

    return allocateFromMemoryTypes(
        requirements,
        requiredFlags,
        alignment,
        false,
        outAllocation
    );
}

void ImageMemoryAllocator::free(const ImageMemoryAllocation &allocation) {
    if (!allocation.valid()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    if (allocation.slabId == 0) {
        vkFreeMemory(device_, allocation.memory, nullptr);
        return;
    }

    auto slabIt = std::find_if(slabs_.begin(), slabs_.end(), [&](const Slab &slab) {
        return slab.id == allocation.slabId;
    });
    if (slabIt == slabs_.end()) {
        return;
    }

    Slab &slab = *slabIt;
    auto insertPos = std::lower_bound(
        slab.freeRanges.begin(),
        slab.freeRanges.end(),
        allocation.offset,
        [](const FreeRange &range, VkDeviceSize offset) { return range.offset < offset; }
    );
    auto inserted = slab.freeRanges.insert(insertPos, FreeRange{allocation.offset, allocation.size});

    // Coalesce with the next range if contiguous.
    if (inserted + 1 != slab.freeRanges.end()) {
        auto next = inserted + 1;
        if (inserted->offset + inserted->size == next->offset) {
            inserted->size += next->size;
            slab.freeRanges.erase(next);
        }
    }
    // Coalesce with the previous range if contiguous.
    if (inserted != slab.freeRanges.begin()) {
        auto prev = inserted - 1;
        if (prev->offset + prev->size == inserted->offset) {
            prev->size += inserted->size;
            slab.freeRanges.erase(inserted);
        }
    }

    if (slab.activeAllocations > 0) {
        --slab.activeAllocations;
    }
    if (slab.activeAllocations == 0) {
        slab.lastFreedTick = ++freeTick_;
        const uint32_t memoryType = slab.memoryTypeIndex;
        VkDeviceSize emptyBytes = 0;
        for (const Slab &other : slabs_) {
            if (other.memoryTypeIndex == memoryType && other.activeAllocations == 0) {
                emptyBytes += other.size;
            }
        }
        // Retain a bounded LRU reserve of empty slabs per memory type to avoid kernel allocation
        // stalls across repeated transitions, while returning older excess slabs immediately.
        while (emptyBytes > kMaxWarmEmptyBytesPerType) {
            auto oldest = slabs_.end();
            for (auto it = slabs_.begin(); it != slabs_.end(); ++it) {
                if (it->memoryTypeIndex == memoryType && it->activeAllocations == 0) {
                    if (oldest == slabs_.end() || it->lastFreedTick < oldest->lastFreedTick) {
                        oldest = it;
                    }
                }
            }
            if (oldest == slabs_.end()) {
                break;
            }
            emptyBytes -= oldest->size;
            vkFreeMemory(device_, oldest->memory, nullptr);
            slabs_.erase(oldest);
        }
    }
}

} // namespace ipr::vulkan
