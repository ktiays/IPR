//
//  Created by ktiays on 2026/11/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/BackdropLuma.h"
#include "WebGPU/ShaderSources.h"
#include "WebGPU/Texture.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>

namespace ipr::webgpu {

namespace {

uint64_t nextBufferPairId() {
    static std::atomic<uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

struct BackdropLumaUniforms {
    uint32_t originX = 0;
    uint32_t originY = 0;
    uint32_t boundsX = 0;
    uint32_t boundsY = 0;
    uint32_t iterations = 0;
    uint32_t threadGroupCount = 0;
};
static_assert(sizeof(BackdropLumaUniforms) == 24, "WGSL's storage layout of BackdropLumaUniforms");

constexpr uint64_t kResultBytes = 16;
constexpr uint32_t kSumThreads = 256;

} // namespace

BackdropLumaPipelines::BackdropLumaPipelines(WGPUDevice device) : device_(device) {
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = stringView(kBackdropLumaShader);
    WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shaderDescriptor.nextInChain = &source.chain;
    shaderDescriptor.label = stringView("IPR backdrop luma");
    shader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shaderDescriptor));

    WGPUBindGroupLayoutEntry averageEntries[3] = {
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
    };
    averageEntries[0].binding = 0;
    averageEntries[0].visibility = WGPUShaderStage_Compute;
    averageEntries[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    averageEntries[0].buffer.hasDynamicOffset = true;
    averageEntries[1].binding = 1;
    averageEntries[1].visibility = WGPUShaderStage_Compute;
    averageEntries[1].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    averageEntries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
    averageEntries[2].binding = 2;
    averageEntries[2].visibility = WGPUShaderStage_Compute;
    averageEntries[2].buffer.type = WGPUBufferBindingType_Storage;
    averageEntries[2].buffer.hasDynamicOffset = true;

    WGPUBindGroupLayoutDescriptor averageLayoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    averageLayoutDescriptor.entryCount = 3;
    averageLayoutDescriptor.entries = averageEntries;
    averageLayout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &averageLayoutDescriptor));
    WGPUBindGroupLayout averageLayouts[] = {averageLayout_.get()};
    WGPUPipelineLayoutDescriptor averagePipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    averagePipelineLayoutDescriptor.bindGroupLayoutCount = 1;
    averagePipelineLayoutDescriptor.bindGroupLayouts = averageLayouts;
    averagePipelineLayout_ = decltype(averagePipelineLayout_)(
        wgpuDeviceCreatePipelineLayout(device_, &averagePipelineLayoutDescriptor)
    );

    WGPUBindGroupLayoutEntry sumEntries[3] = {
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
    };
    sumEntries[0].binding = 0;
    sumEntries[0].visibility = WGPUShaderStage_Compute;
    sumEntries[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    sumEntries[0].buffer.hasDynamicOffset = true;
    sumEntries[1].binding = 3;
    sumEntries[1].visibility = WGPUShaderStage_Compute;
    sumEntries[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    sumEntries[1].buffer.hasDynamicOffset = true;
    sumEntries[2].binding = 4;
    sumEntries[2].visibility = WGPUShaderStage_Compute;
    sumEntries[2].buffer.type = WGPUBufferBindingType_Storage;

    WGPUBindGroupLayoutDescriptor sumLayoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    sumLayoutDescriptor.entryCount = 3;
    sumLayoutDescriptor.entries = sumEntries;
    sumLayout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &sumLayoutDescriptor));
    WGPUBindGroupLayout sumLayouts[] = {sumLayout_.get()};
    WGPUPipelineLayoutDescriptor sumPipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    sumPipelineLayoutDescriptor.bindGroupLayoutCount = 1;
    sumPipelineLayoutDescriptor.bindGroupLayouts = sumLayouts;
    sumPipelineLayout_ = decltype(sumPipelineLayout_)(
        wgpuDeviceCreatePipelineLayout(device_, &sumPipelineLayoutDescriptor)
    );
}

WGPUComputePipeline BackdropLumaPipelines::averagePipeline() {
    if (!averagePipeline_ && shader_ && averagePipelineLayout_) {
        WGPUComputePipelineDescriptor descriptor = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        descriptor.label = stringView("IPR backdrop average luma");
        descriptor.layout = averagePipelineLayout_.get();
        descriptor.compute.module = shader_.get();
        descriptor.compute.entryPoint = stringView("backdropAverageLumaKernel");
        averagePipeline_ = decltype(averagePipeline_)(wgpuDeviceCreateComputePipeline(device_, &descriptor));
    }
    return averagePipeline_.get();
}

WGPUComputePipeline BackdropLumaPipelines::sumPipeline() {
    if (!sumPipeline_ && shader_ && sumPipelineLayout_) {
        WGPUComputePipelineDescriptor descriptor = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        descriptor.label = stringView("IPR backdrop sum luma");
        descriptor.layout = sumPipelineLayout_.get();
        descriptor.compute.module = shader_.get();
        descriptor.compute.entryPoint = stringView("backdropSumLumaKernel");
        sumPipeline_ = decltype(sumPipeline_)(wgpuDeviceCreateComputePipeline(device_, &descriptor));
    }
    return sumPipeline_.get();
}

void BackdropLumaPipelines::prepareAsync(PipelinePreparation &preparation) {
    if (!shader_ || !averagePipelineLayout_ || !sumPipelineLayout_) {
        preparation.noteFailure();
        return;
    }
    if (!averagePipeline_) {
        WGPUComputePipelineDescriptor descriptor = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        descriptor.label = stringView("IPR backdrop average luma");
        descriptor.layout = averagePipelineLayout_.get();
        descriptor.compute.module = shader_.get();
        descriptor.compute.entryPoint = stringView("backdropAverageLumaKernel");
        preparation.createComputePipeline(descriptor, [this](ComputePipelineHandle handle) {
            if (!averagePipeline_) {
                averagePipeline_ = std::move(handle);
            }
        });
    }
    if (!sumPipeline_) {
        WGPUComputePipelineDescriptor descriptor = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        descriptor.label = stringView("IPR backdrop sum luma");
        descriptor.layout = sumPipelineLayout_.get();
        descriptor.compute.module = shader_.get();
        descriptor.compute.entryPoint = stringView("backdropSumLumaKernel");
        preparation.createComputePipeline(descriptor, [this](ComputePipelineHandle handle) {
            if (!sumPipeline_) {
                sumPipeline_ = std::move(handle);
            }
        });
    }
}

BackdropLumaPipelines::BufferPair BackdropLumaPipelines::acquireBufferPair() {
    if (!readbackPool_->pairs.empty()) {
        BufferPair reused = std::move(readbackPool_->pairs.back());
        readbackPool_->pairs.pop_back();
        return reused;
    }
    WGPUBufferDescriptor resultDescriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
    resultDescriptor.label = stringView("IPR backdrop luma result");
    resultDescriptor.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc;
    resultDescriptor.size = kResultBytes;

    WGPUBufferDescriptor readbackDescriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
    readbackDescriptor.label = stringView("IPR backdrop luma readback");
    readbackDescriptor.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
    readbackDescriptor.size = kResultBytes;

    return {
        nextBufferPairId(),
        BufferHandle(wgpuDeviceCreateBuffer(device_, &resultDescriptor)),
        BufferHandle(wgpuDeviceCreateBuffer(device_, &readbackDescriptor)),
    };
}

void BackdropLumaPipelines::record(
    FrameEncoder &encoder,
    UploadArena &uploads,
    UploadArena &scratch,
    uint32_t storageOffsetAlignment,
    const rendering::SurfaceRef &surface,
    const rendering::PixelBounds &region,
    std::function<void(float)> completion,
    std::vector<PendingBackdropLumaMeasurement> &pending
) {
    Texture *sourceTexture = texture(surface);
    WGPUComputePipeline average = averagePipeline();
    WGPUComputePipeline sum = sumPipeline();
    if (!sourceTexture || region.width <= 0 || region.height <= 0 || !completion || !average || !sum) {
        return;
    }
    const uint32_t originX = static_cast<uint32_t>(std::max<int32_t>(region.x, 0));
    const uint32_t originY = static_cast<uint32_t>(std::max<int32_t>(region.y, 0));
    const uint32_t boundsX = std::min<uint32_t>(
        static_cast<uint32_t>(std::max<int32_t>(region.x + region.width, 0)),
        sourceTexture->width()
    );
    const uint32_t boundsY = std::min<uint32_t>(
        static_cast<uint32_t>(std::max<int32_t>(region.y + region.height, 0)),
        sourceTexture->height()
    );
    if (boundsX <= originX || boundsY <= originY) {
        return;
    }
    WGPUTextureView sourceView = sourceTexture->view();
    if (!sourceView) {
        return;
    }
    const uint32_t extentX = boundsX - originX;
    const uint32_t extentY = boundsY - originY;
    const uint32_t threadsX = (extentX + 7u) / 8u;
    const uint32_t groupsX = (threadsX + 15u) / 16u;
    const uint32_t groupsY = (extentY + 15u) / 16u;
    const uint32_t groups = groupsX * groupsY;
    const uint32_t iterations = (groups + kSumThreads - 1u) / kSumThreads;
    const uint32_t alignment = std::max<uint32_t>(storageOffsetAlignment, 16u);

    const UploadAllocation uniformData = uploads.allocate(32, alignment);
    const uint64_t bucketedPartialBytes = static_cast<uint64_t>(bucketedElementCount(groups)) * 16u;
    const UploadAllocation partialData = scratch.allocate(bucketedPartialBytes, alignment);
    if (!uniformData || !partialData) {
        return;
    }
    BufferPair pair = acquireBufferPair();
    if (!pair.resultBuffer || !pair.readbackBuffer) {
        return;
    }

    const BackdropLumaUniforms uniforms = {
        originX,
        originY,
        boundsX,
        boundsY,
        iterations,
        groups,
    };
    std::memset(uniformData.bytes, 0, uniformData.size);
    std::memcpy(uniformData.bytes, &uniforms, sizeof(uniforms));

    BindGroupKey averageKey;
    averageKey.layout = reinterpret_cast<uintptr_t>(averageLayout_.get());
    averageKey.words[0] = uniformData.bufferId;
    averageKey.words[1] = uniformData.size;
    averageKey.words[2] = sourceTexture->id();
    averageKey.words[3] = partialData.bufferId;
    averageKey.words[4] = partialData.size;
    auto averageBindGroup = bindGroups_.get(device_, averageLayout_.get(), averageKey, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
        for (size_t index = 0; index < 3; ++index) {
            entries[index] = WGPU_BIND_GROUP_ENTRY_INIT;
        }
        entries[0].binding = 0;
        entries[0].buffer = uniformData.buffer;
        entries[0].offset = 0;
        entries[0].size = uniformData.size;
        entries[1].binding = 1;
        entries[1].textureView = sourceView;
        entries[2].binding = 2;
        entries[2].buffer = partialData.buffer;
        entries[2].offset = 0;
        entries[2].size = partialData.size;
        return 3;
    });

    BindGroupKey sumKey;
    sumKey.layout = reinterpret_cast<uintptr_t>(sumLayout_.get());
    sumKey.words[0] = uniformData.bufferId;
    sumKey.words[1] = uniformData.size;
    sumKey.words[2] = partialData.bufferId;
    sumKey.words[3] = partialData.size;
    sumKey.words[4] = pair.id;
    auto sumBindGroup = bindGroups_.get(device_, sumLayout_.get(), sumKey, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
        for (size_t index = 0; index < 3; ++index) {
            entries[index] = WGPU_BIND_GROUP_ENTRY_INIT;
        }
        entries[0].binding = 0;
        entries[0].buffer = uniformData.buffer;
        entries[0].offset = 0;
        entries[0].size = uniformData.size;
        entries[1].binding = 3;
        entries[1].buffer = partialData.buffer;
        entries[1].offset = 0;
        entries[1].size = partialData.size;
        entries[2].binding = 4;
        entries[2].buffer = pair.resultBuffer.get();
        entries[2].offset = 0;
        entries[2].size = kResultBytes;
        return 3;
    });

    if (!averageBindGroup || !sumBindGroup) {
        readbackPool_->recycle(std::move(pair));
        return;
    }

    const std::array<uint32_t, 2> dynamicOffsets = {
        static_cast<uint32_t>(uniformData.offset),
        static_cast<uint32_t>(partialData.offset),
    };
    encoder.addComputeDispatch({surface}, {}, [average, averageBindGroup, dynamicOffsets, groupsX, groupsY](WGPUComputePassEncoder pass) {
        wgpuComputePassEncoderSetPipeline(pass, average);
        wgpuComputePassEncoderSetBindGroup(pass, 0, averageBindGroup->get(), 2, dynamicOffsets.data());
        wgpuComputePassEncoderDispatchWorkgroups(pass, groupsX, groupsY, 1);
    });

    encoder.addComputeDispatch({}, {}, [sum, sumBindGroup, dynamicOffsets](WGPUComputePassEncoder pass) {
        wgpuComputePassEncoderSetPipeline(pass, sum);
        wgpuComputePassEncoderSetBindGroup(pass, 0, sumBindGroup->get(), 2, dynamicOffsets.data());
        wgpuComputePassEncoderDispatchWorkgroups(pass, 1, 1, 1);
    });

    WGPUBuffer sourceBuffer = pair.resultBuffer.get();
    WGPUBuffer destinationBuffer = pair.readbackBuffer.get();
    encoder.appendNativeBlit({}, {}, [sourceBuffer, destinationBuffer](WGPUCommandEncoder commandEncoder) {
        wgpuCommandEncoderCopyBufferToBuffer(commandEncoder, sourceBuffer, 0, destinationBuffer, 0, kResultBytes);
    });

    pending.push_back({pair.id, std::move(pair.resultBuffer), std::move(pair.readbackBuffer), std::move(completion)});
}

void BackdropLumaPipelines::submitPending(std::vector<PendingBackdropLumaMeasurement> &pending) {
    struct MapContext {
        std::shared_ptr<ReadbackPool> pool;
        BufferPair pair;
        std::function<void(float)> completion;
    };
    std::vector<PendingBackdropLumaMeasurement> submitted;
    submitted.swap(pending);
    for (auto &entry : submitted) {
        if (!entry.resultBuffer || !entry.readbackBuffer) {
            continue;
        }
        ++readbackPool_->inFlight;
        auto context = std::make_unique<MapContext>(MapContext{
            readbackPool_,
            {entry.id, std::move(entry.resultBuffer), std::move(entry.readbackBuffer)},
            std::move(entry.completion),
        });
        WGPUBuffer rawBuffer = context->pair.readbackBuffer.get();
        WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        callback.mode = WGPUCallbackMode_AllowProcessEvents;
        callback.callback = [](WGPUMapAsyncStatus status, WGPUStringView message, void *userdata1, void *) {
            std::unique_ptr<MapContext> context(static_cast<MapContext *>(userdata1));
            if (context->pool && context->pool->inFlight > 0) {
                --context->pool->inFlight;
            }
            if (status == WGPUMapAsyncStatus_CallbackCancelled) {
                return;
            }
            if (status != WGPUMapAsyncStatus_Success) {
                IPR_REPORT_ERROR("WebGPU", "mapping a backdrop luma buffer failed: ", string(message));
                return;
            }
            const auto *sums = static_cast<const float *>(
                wgpuBufferGetConstMappedRange(context->pair.readbackBuffer.get(), 0, kResultBytes)
            );
            float rawLuma = -1.0f;
            if (sums) {
                const float alpha = sums[3];
                if (alpha > 0.0f && std::isfinite(alpha)) {
                    const double weighted =
                        0.2126 * static_cast<double>(sums[0]) +
                        0.7152 * static_cast<double>(sums[1]) +
                        0.0722 * static_cast<double>(sums[2]);
                    rawLuma = static_cast<float>(weighted / static_cast<double>(alpha));
                }
            }
            wgpuBufferUnmap(context->pair.readbackBuffer.get());
            if (context->pool) {
                context->pool->recycle(std::move(context->pair));
            }
            if (context->completion) {
                context->completion(rawLuma);
            }
        };
        callback.userdata1 = context.release();
        wgpuBufferMapAsync(rawBuffer, WGPUMapMode_Read, 0, kResultBytes, callback);
    }
}

void BackdropLumaPipelines::discardPending(std::vector<PendingBackdropLumaMeasurement> &pending) {
    for (auto &entry : pending) {
        readbackPool_->recycle({entry.id, std::move(entry.resultBuffer), std::move(entry.readbackBuffer)});
    }
    pending.clear();
}

} // namespace ipr::webgpu
