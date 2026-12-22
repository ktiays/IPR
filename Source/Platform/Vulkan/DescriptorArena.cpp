//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/DescriptorArena.h"
#include "Diagnostics/Diagnostics.h"
#include <array>

namespace ipr::vulkan {

namespace {

constexpr const char *kCategory = "VulkanDescriptorArena";
constexpr uint32_t kSetsPerPool = 256;

} // namespace

DescriptorArena::DescriptorArena(Device &device)
    : device_(device),
      poolState_(std::make_shared<PoolState>()) {}

DescriptorArena::~DescriptorArena() {
    poolState_->alive = false;
    purge();
}

VkDescriptorPool DescriptorArena::createPool() {
    const std::array<VkDescriptorPoolSize, 7> sizes = {{
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSetsPerPool * 4},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSetsPerPool * 3},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSetsPerPool * 4},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kSetsPerPool * 3},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSetsPerPool * 2},
        {VK_DESCRIPTOR_TYPE_SAMPLER, kSetsPerPool * 2},
        {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, kSetsPerPool * 2},
    }};

    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = kSetsPerPool;
    poolInfo.poolSizeCount = static_cast<uint32_t>(sizes.size());
    poolInfo.pPoolSizes = sizes.data();

    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(device_.device(), &poolInfo, nullptr, &pool) != VK_SUCCESS) {
        IPR_REPORT_ERROR(kCategory, "vkCreateDescriptorPool failed");
        return VK_NULL_HANDLE;
    }
    return pool;
}

VkDescriptorSet DescriptorArena::allocate(
    VkDescriptorSetLayout layout,
    std::span<const DescriptorBinding> bindings
) {
    if (layout == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    auto tryAllocateFrom = [&](VkDescriptorPool pool) -> VkDescriptorSet {
        VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocInfo.descriptorPool = pool;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts = &layout;
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(device_.device(), &allocInfo, &set) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        return set;
    };

    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    if (!activePools_.empty()) {
        descriptorSet = tryAllocateFrom(activePools_.back());
    }
    if (descriptorSet == VK_NULL_HANDLE && !poolState_->freePools.empty()) {
        VkDescriptorPool reused = poolState_->freePools.back();
        poolState_->freePools.pop_back();
        activePools_.push_back(reused);
        descriptorSet = tryAllocateFrom(reused);
    }
    if (descriptorSet == VK_NULL_HANDLE) {
        VkDescriptorPool created = createPool();
        if (created == VK_NULL_HANDLE) {
            return VK_NULL_HANDLE;
        }
        activePools_.push_back(created);
        descriptorSet = tryAllocateFrom(created);
        if (descriptorSet == VK_NULL_HANDLE) {
            IPR_REPORT_ERROR(kCategory, "vkAllocateDescriptorSets failed on fresh pool");
            return VK_NULL_HANDLE;
        }
    }

    if (!bindings.empty()) {
        constexpr size_t kInlineBindings = 8;
        std::array<VkDescriptorBufferInfo, kInlineBindings> inlineBuffers{};
        std::array<VkDescriptorImageInfo, kInlineBindings> inlineImages{};
        std::array<VkWriteDescriptorSet, kInlineBindings> inlineWrites{};
        std::vector<VkDescriptorBufferInfo> heapBuffers;
        std::vector<VkDescriptorImageInfo> heapImages;
        std::vector<VkWriteDescriptorSet> heapWrites;

        VkDescriptorBufferInfo *bufferInfos = inlineBuffers.data();
        VkDescriptorImageInfo *imageInfos = inlineImages.data();
        VkWriteDescriptorSet *writes = inlineWrites.data();
        if (bindings.size() > kInlineBindings) {
            heapBuffers.resize(bindings.size());
            heapImages.resize(bindings.size());
            heapWrites.resize(bindings.size());
            bufferInfos = heapBuffers.data();
            imageInfos = heapImages.data();
            writes = heapWrites.data();
        }

        for (size_t index = 0; index < bindings.size(); ++index) {
            const DescriptorBinding &entry = bindings[index];
            VkWriteDescriptorSet &write = writes[index];
            write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = descriptorSet;
            write.dstBinding = entry.binding;
            write.descriptorCount = 1;
            write.descriptorType = entry.type;

            if (entry.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
                entry.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) {
                bufferInfos[index] = {entry.buffer, entry.offset, entry.range};
                write.pBufferInfo = &bufferInfos[index];
            } else {
                imageInfos[index] = {entry.sampler, entry.imageView, entry.imageLayout};
                write.pImageInfo = &imageInfos[index];
            }
        }
        vkUpdateDescriptorSets(
            device_.device(),
            static_cast<uint32_t>(bindings.size()),
            writes,
            0,
            nullptr
        );
    }

    return descriptorSet;
}

void DescriptorArena::endFrame() {
    if (activePools_.empty()) {
        return;
    }
    std::vector<VkDescriptorPool> used = std::move(activePools_);
    activePools_.clear();
    VkDevice vkDevice = device_.device();
    std::shared_ptr<PoolState> state = poolState_;
    device_.retire([vkDevice, state, used = std::move(used)]() mutable {
        if (state->alive) {
            for (VkDescriptorPool pool : used) {
                vkResetDescriptorPool(vkDevice, pool, 0);
                state->freePools.push_back(pool);
            }
            return;
        }
        for (VkDescriptorPool pool : used) {
            if (pool != VK_NULL_HANDLE) {
                vkDestroyDescriptorPool(vkDevice, pool, nullptr);
            }
        }
    });
}

void DescriptorArena::purge() {
    VkDevice vkDevice = device_.device();
    std::vector<VkDescriptorPool> all = std::move(activePools_);
    activePools_.clear();
    for (VkDescriptorPool pool : poolState_->freePools) {
        all.push_back(pool);
    }
    poolState_->freePools.clear();
    if (!all.empty()) {
        device_.retire([vkDevice, all = std::move(all)]() {
            for (VkDescriptorPool pool : all) {
                if (pool != VK_NULL_HANDLE) {
                    vkDestroyDescriptorPool(vkDevice, pool, nullptr);
                }
            }
        });
    }
}

} // namespace ipr::vulkan
