//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/CornerMask.h"
#include "WebGPU/PixelFormat.h"
#include "WebGPU/ShaderSources.h"
#include "WebGPU/Texture.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>

namespace ipr::webgpu {

static_assert(sizeof(rendering::CornerMaskVertex) == 24, "the corner mask's vertex layout");

namespace {

BindGroupLayoutHandle makeLayout(WGPUDevice device, uint32_t firstBinding, WGPUShaderStage storageVisibility) {
    WGPUBindGroupLayoutEntry entries[2] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    entries[0].binding = firstBinding;
    entries[0].visibility = WGPUShaderStage_Fragment;
    // Read with `textureLoad`: unfilterable float takes every float format.
    entries[0].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    entries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[1].binding = firstBinding + 1;
    entries[1].visibility = storageVisibility;
    entries[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[1].buffer.hasDynamicOffset = true;
    WGPUBindGroupLayoutDescriptor descriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    descriptor.entryCount = 2;
    descriptor.entries = entries;
    return BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device, &descriptor));
}

template <typename Action>
bool withPipelineDescriptor(
    WGPUDevice device,
    WGPUShaderModule shader,
    WGPUPipelineLayout savePipelineLayout,
    WGPUPipelineLayout restorePipelineLayout,
    uint32_t kindIndex,
    WGPUTextureFormat format,
    Action &&action
) {
    const bool save = kindIndex == 0;
    const bool multiply = kindIndex == 1;
    if (!shader || !savePipelineLayout || !restorePipelineLayout || format == WGPUTextureFormat_Undefined ||
        (!save && !supportsBlending(device, format))) {
        return false;
    }
    // Two-draw corner restore: first multiply destination by corner coverage alpha, then add saved
    // corners. The save pass writes without blending.
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    if (multiply) {
        blend.color = {WGPUBlendOperation_Add, WGPUBlendFactor_Zero, WGPUBlendFactor_SrcAlpha};
        blend.alpha = {WGPUBlendOperation_Add, WGPUBlendFactor_Zero, WGPUBlendFactor_SrcAlpha};
    } else {
        blend.color = {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_One};
        blend.alpha = {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_One};
    }
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.blend = save ? nullptr : &blend;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = shader;
    fragment.entryPoint = stringView(
        save ? "cornerMaskSaveFragment" : (multiply ? "cornerMaskMultiplyFragment" : "cornerMaskAddFragment")
    );
    fragment.targetCount = 1;
    fragment.targets = &target;
    WGPUVertexAttribute attributes[3];
    for (uint32_t index = 0; index < 3; ++index) {
        attributes[index] = WGPU_VERTEX_ATTRIBUTE_INIT;
        attributes[index].shaderLocation = index;
        attributes[index].format = WGPUVertexFormat_Float32x2;
        attributes[index].offset = index * 8;
    }
    WGPUVertexBufferLayout vertices = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    vertices.stepMode = WGPUVertexStepMode_Vertex;
    vertices.arrayStride = sizeof(rendering::CornerMaskVertex);
    vertices.attributeCount = 3;
    vertices.attributes = attributes;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView("IPR corner mask");
    descriptor.layout = save ? savePipelineLayout : restorePipelineLayout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView(save ? "cornerMaskSaveVertex" : "cornerMaskVertex");
    descriptor.vertex.bufferCount = save ? 0 : 1;
    descriptor.vertex.buffers = save ? nullptr : &vertices;
    descriptor.primitive.topology = save ? WGPUPrimitiveTopology_TriangleStrip : WGPUPrimitiveTopology_TriangleList;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragment;
    action(descriptor);
    return true;
}

} // namespace

CornerMaskPipelines::CornerMaskPipelines(WGPUDevice device) : device_(device) {
    // The image functions take derivatives in branches on the restore's uniform parameters.
    const std::string code = std::string("diagnostic(off, derivative_uniformity);\n") + kAnalyticImageShader + kCornerMaskShader;
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = {code.data(), code.size()};
    WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shaderDescriptor.nextInChain = &source.chain;
    shaderDescriptor.label = stringView("IPR corner mask");
    shader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shaderDescriptor));
    saveLayout_ = makeLayout(device_, 0, WGPUShaderStage_Vertex | WGPUShaderStage_Fragment);
    restoreLayout_ = makeLayout(device_, 2, WGPUShaderStage_Vertex | WGPUShaderStage_Fragment);
    for (auto [layout, pipelineLayout] : {std::pair{&saveLayout_, &savePipelineLayout_}, std::pair{&restoreLayout_, &restorePipelineLayout_}}) {
        WGPUBindGroupLayout layouts[] = {layout->get()};
        WGPUPipelineLayoutDescriptor descriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        descriptor.bindGroupLayoutCount = 1;
        descriptor.bindGroupLayouts = layouts;
        *pipelineLayout = std::remove_reference_t<decltype(*pipelineLayout)>(wgpuDeviceCreatePipelineLayout(device_, &descriptor));
    }
}

WGPURenderPipeline CornerMaskPipelines::pipeline(Kind kind, WGPUTextureFormat format) {
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(kind);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withPipelineDescriptor(
        device_,
        shader_.get(),
        savePipelineLayout_.get(),
        restorePipelineLayout_.get(),
        static_cast<uint32_t>(kind),
        format,
        [&](const WGPURenderPipelineDescriptor &descriptor) {
            created = wgpuDeviceCreateRenderPipeline(device_, &descriptor);
        }
    );
    if (!created) {
        return nullptr;
    }
    pipelines_.emplace(key, RenderPipelineHandle(created));
    return created;
}

void CornerMaskPipelines::prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation) {
    if (format == WGPUTextureFormat_Undefined) {
        return;
    }
    for (const Kind kind : {Kind::save, Kind::multiply, Kind::add}) {
        if (kind != Kind::save && !supportsBlending(device_, format)) {
            continue;
        }
        const uint64_t key = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(kind);
        if (pipelines_.contains(key)) {
            continue;
        }
        if (!withPipelineDescriptor(
                device_,
                shader_.get(),
                savePipelineLayout_.get(),
                restorePipelineLayout_.get(),
                static_cast<uint32_t>(kind),
                format,
                [&](const WGPURenderPipelineDescriptor &descriptor) {
                    preparation.createRenderPipeline(descriptor, [this, key](RenderPipelineHandle handle) {
                        pipelines_.try_emplace(key, std::move(handle));
                    });
                }
            )) {
            preparation.noteFailure();
        }
    }
}

bool CornerMaskPipelines::hasPipelines(WGPUTextureFormat format) {
    return pipeline(Kind::save, format) && pipeline(Kind::multiply, format) && pipeline(Kind::add, format);
}

bool CornerMaskPipelines::recordSave(
    FrameEncoder &encoder,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    const rendering::SurfaceRef &destination,
    const rendering::SurfaceRef &saved,
    const std::vector<rendering::CornerMaskSave> &saves
) {
    Texture *source = texture(destination);
    const Texture *output = texture(saved);
    WGPURenderPipeline savePipeline = output ? pipeline(Kind::save, output->format()) : nullptr;
    if (!source || !savePipeline) {
        return false;
    }
    struct SavedRegionData {
        std::array<float, 4> clipRect{};
        std::array<int32_t, 2> offset{};
        std::array<int32_t, 2> padding{};
    };
    static_assert(sizeof(SavedRegionData) == 32, "WGSL's storage layout of SavedRegion");
    const uint32_t targetWidth = output->width();
    const uint32_t targetHeight = output->height();
    std::vector<SavedRegionData> regions;
    regions.reserve(saves.size());
    for (const rendering::CornerMaskSave &save : saves) {
        const uint32_t x = std::min(save.atlas[0], targetWidth);
        const uint32_t y = std::min(save.atlas[1], targetHeight);
        const uint32_t width = std::min(save.atlas[2], targetWidth - x);
        const uint32_t height = std::min(save.atlas[3], targetHeight - y);
        if (width == 0 || height == 0) {
            continue;
        }
        const float left = 2.0f * static_cast<float>(x) / static_cast<float>(targetWidth) - 1.0f;
        const float right = 2.0f * static_cast<float>(x + width) / static_cast<float>(targetWidth) - 1.0f;
        const float top = 1.0f - 2.0f * static_cast<float>(y) / static_cast<float>(targetHeight);
        const float bottom = 1.0f - 2.0f * static_cast<float>(y + height) / static_cast<float>(targetHeight);
        regions.push_back({{left, top, right, bottom}, save.offset, {0, 0}});
    }
    const uint32_t instanceCount = static_cast<uint32_t>(regions.size());
    if (regions.empty()) {
        regions.push_back({});
    }
    const size_t actualBytes = regions.size() * sizeof(regions[0]);
    const size_t bucketedBytes = bucketedElementCount(regions.size()) * sizeof(regions[0]);
    const UploadAllocation regionData = uploads.allocate((bucketedBytes + 15) & ~size_t{15}, storageOffsetAlignment);
    if (!regionData) {
        return false;
    }
    std::memset(regionData.bytes, 0, regionData.size);
    std::memcpy(regionData.bytes, regions.data(), actualBytes);
    BindGroupKey key;
    key.layout = reinterpret_cast<uintptr_t>(saveLayout_.get());
    key.words[0] = source->id();
    key.words[1] = regionData.bufferId;
    key.words[2] = regionData.size;
    auto bindGroup = bindGroups_.get(device_, saveLayout_.get(), key, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
        entries[0] = WGPU_BIND_GROUP_ENTRY_INIT;
        entries[0].binding = 0;
        entries[0].textureView = source->levelView(0);
        entries[1] = WGPU_BIND_GROUP_ENTRY_INIT;
        entries[1].binding = 1;
        entries[1].buffer = regionData.buffer;
        entries[1].offset = 0;
        entries[1].size = regionData.size;
        return 2;
    });
    if (!bindGroup) {
        return false;
    }
    const uint32_t dynamicOffset = static_cast<uint32_t>(regionData.offset);
    const size_t operation = encoder.beginDraw({saved, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
    encoder.addDraw(operation, {destination}, [savePipeline, bindGroup, dynamicOffset, instanceCount](WGPURenderPassEncoder pass, const DrawTarget &) {
        if (instanceCount == 0) {
            return;
        }
        wgpuRenderPassEncoderSetPipeline(pass, savePipeline);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, bindGroup->get(), 1, &dynamicOffset);
        wgpuRenderPassEncoderDraw(pass, 4, instanceCount, 0, 0);
    });
    encoder.endDraw(operation);
    return true;
}

bool CornerMaskPipelines::recordRestore(
    FrameEncoder &encoder,
    size_t operation,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    const rendering::CornerMaskDraw &draw,
    const rendering::SurfaceRef &saved,
    WGPUTextureFormat format
) {
    Texture *savedTexture = texture(saved);
    WGPURenderPipeline multiply = pipeline(Kind::multiply, format);
    WGPURenderPipeline add = pipeline(Kind::add, format);
    if (!savedTexture || !multiply || !add || !draw.indices || draw.vertices.empty() || draw.indices->indices.empty()) {
        return false;
    }
    CornerMaskParameters parameters;
    parameters.projection = draw.projection;
    parameters.blend = draw.blend;
    parameters.continuous = draw.continuous ? 1u : 0u;
    parameters.clampsCoordinates = draw.clampsCoordinates ? 1 : 0;
    const auto &indices = draw.indices->indices;
    const UploadAllocation parameterData = uploads.allocate(sizeof(parameters), storageOffsetAlignment);
    const UploadAllocation vertexData = uploads.allocate(draw.vertices.size() * sizeof(rendering::CornerMaskVertex), 4);
    const UploadAllocation indexData = uploads.allocate((indices.size() * sizeof(uint16_t) + 3) & ~size_t{3}, 4);
    if (!parameterData || !vertexData || !indexData) {
        return false;
    }
    std::memcpy(parameterData.bytes, &parameters, sizeof(parameters));
    std::memcpy(vertexData.bytes, draw.vertices.data(), vertexData.size);
    std::memcpy(indexData.bytes, indices.data(), indices.size() * sizeof(uint16_t));
    BindGroupKey key;
    key.layout = reinterpret_cast<uintptr_t>(restoreLayout_.get());
    key.words[0] = savedTexture->id();
    key.words[1] = parameterData.bufferId;
    key.words[2] = parameterData.size;
    auto bindGroup = bindGroups_.get(device_, restoreLayout_.get(), key, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
        entries[0] = WGPU_BIND_GROUP_ENTRY_INIT;
        entries[0].binding = 2;
        entries[0].textureView = savedTexture->levelView(0);
        entries[1] = WGPU_BIND_GROUP_ENTRY_INIT;
        entries[1].binding = 3;
        entries[1].buffer = parameterData.buffer;
        entries[1].offset = 0;
        entries[1].size = parameterData.size;
        return 2;
    });
    if (!bindGroup) {
        return false;
    }
    const uint32_t dynamicOffset = static_cast<uint32_t>(parameterData.offset);
    const uint32_t indexCount = static_cast<uint32_t>(indices.size());
    const auto scissor = draw.scissor;
    const auto restored = draw.restoredScissor;
    encoder.addDraw(operation, {saved}, [multiply, add, bindGroup, dynamicOffset, vertexData, indexData, indexCount, scissor, restored](
                                             WGPURenderPassEncoder pass, const DrawTarget &target) {
        const auto clamped = [&](const std::array<uint32_t, 4> &rect) {
            const uint32_t x = std::min(rect[0], target.texture->width());
            const uint32_t y = std::min(rect[1], target.texture->height());
            return std::array<uint32_t, 4>{x, y, std::min(rect[2], target.texture->width() - x), std::min(rect[3], target.texture->height() - y)};
        };
        const auto clip = clamped(scissor);
        if (clip[2] == 0 || clip[3] == 0) {
            return;
        }
        wgpuRenderPassEncoderSetScissorRect(pass, clip[0], clip[1], clip[2], clip[3]);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, bindGroup->get(), 1, &dynamicOffset);
        wgpuRenderPassEncoderSetVertexBuffer(pass, 0, vertexData.buffer, vertexData.offset, vertexData.size);
        wgpuRenderPassEncoderSetIndexBuffer(pass, indexData.buffer, WGPUIndexFormat_Uint16, indexData.offset, indexData.size);
        for (WGPURenderPipeline state : {multiply, add}) {
            wgpuRenderPassEncoderSetPipeline(pass, state);
            wgpuRenderPassEncoderDrawIndexed(pass, indexCount, 1, 0, 0, 0);
        }
        const auto whole = clamped(restored);
        wgpuRenderPassEncoderSetScissorRect(pass, whole[0], whole[1], whole[2], whole[3]);
    });
    return true;
}

} // namespace ipr::webgpu
