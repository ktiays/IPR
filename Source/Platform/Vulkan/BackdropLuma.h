//
//  Created by ktiays on 2026/11/17.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "Vulkan/DescriptorArena.h"
#include "Vulkan/Device.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/MappedBuffer.h"
#include "Vulkan/ShaderModule.h"
#include "Vulkan/UploadArena.h"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace ipr::vulkan {

/// One recorded backdrop luma measurement awaiting GPU submission or unsubmitted cleanup.
struct PendingBackdropLumaMeasurement {
    std::shared_ptr<MappedBuffer> resultBuffer;
    std::function<void(float)> completion;
};

/// Two-pass compute reduction of a captured backdrop surface's average luminance (`Shaders/BackdropLuma.comp`).
class BackdropLumaPipelines {
public:
    explicit BackdropLumaPipelines(Device &device);
    ~BackdropLumaPipelines();

    BackdropLumaPipelines(const BackdropLumaPipelines &) = delete;
    BackdropLumaPipelines &operator=(const BackdropLumaPipelines &) = delete;

    void prepare() { ensureInitialized(); }

    void record(
        FrameEncoder &encoder,
        DescriptorArena &descriptors,
        UploadArena &uploads,
        UploadArena &scratch,
        uint32_t storageOffsetAlignment,
        const rendering::SurfaceRef &surface,
        const rendering::PixelBounds &region,
        std::function<void(float)> completion,
        std::vector<PendingBackdropLumaMeasurement> &pending
    );

    void submitPending(Device &device, std::vector<PendingBackdropLumaMeasurement> &pending);
    void discardPending(std::vector<PendingBackdropLumaMeasurement> &pending);

    bool hasPendingMeasurements() const {
        return readbackPool_->inFlight > 0;
    }

private:
    struct ReadbackPool {
        std::vector<std::shared_ptr<MappedBuffer>> buffers;
        size_t inFlight = 0;

        void recycle(std::shared_ptr<MappedBuffer> buffer) {
            if (buffer && buffer->handle() != VK_NULL_HANDLE) {
                buffers.push_back(std::move(buffer));
            }
        }
    };

    bool ensureInitialized();
    std::shared_ptr<MappedBuffer> acquireResultBuffer();

    Device &device_;
    bool initialized_ = false;
    ShaderModule averageShader_;
    ShaderModule sumShader_;
    VkDescriptorSetLayout averageLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout sumLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout averagePipelineLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout sumPipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline averagePipeline_ = VK_NULL_HANDLE;
    VkPipeline sumPipeline_ = VK_NULL_HANDLE;
    std::shared_ptr<ReadbackPool> readbackPool_ = std::make_shared<ReadbackPool>();
};

} // namespace ipr::vulkan
