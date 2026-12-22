//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/Projection.h"
#include "WebGPU/ShaderSources.h"
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace ipr::webgpu {

namespace {

template <typename Action>
bool withPipelineDescriptor(
    WGPUShaderModule shader,
    WGPUPipelineLayout layout,
    WGPUTextureFormat format,
    Action &&action
) {
    if (!shader || !layout || format == WGPUTextureFormat_Undefined) {
        return false;
    }
    // The target is cleared and written without blending (Metal's full-screen pipeline).
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = shader;
    fragment.entryPoint = stringView("projectColorFragment");
    fragment.targetCount = 1;
    fragment.targets = &target;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView("IPR projection");
    descriptor.layout = layout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView("projectionVertex");
    descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragment;
    action(descriptor);
    return true;
}

} // namespace

ProjectionPipelines::ProjectionPipelines(WGPUDevice device) : device_(device) {
    const std::string code = std::string(kRoundedClipCoverageShader) + kSamplingShader + kProjectionShader;
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = {code.data(), code.size()};
    WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shaderDescriptor.nextInChain = &source.chain;
    shaderDescriptor.label = stringView("IPR projection");
    shader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shaderDescriptor));

    WGPUBindGroupLayoutEntry clipEntry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    clipEntry.binding = 0;
    clipEntry.visibility = WGPUShaderStage_Fragment;
    clipEntry.buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    clipEntry.buffer.minBindingSize = sizeof(RoundedClipData);
    WGPUBindGroupLayoutDescriptor clipDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    clipDescriptor.entryCount = 1;
    clipDescriptor.entries = &clipEntry;
    clipLayout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &clipDescriptor));

    WGPUBindGroupLayoutEntry entries[3] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Fragment;
    entries[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[0].buffer.minBindingSize = sizeof(ProjectionParameters);
    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Fragment;
    entries[1].texture.sampleType = WGPUTextureSampleType_Float;
    entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Fragment;
    entries[2].sampler.type = WGPUSamplerBindingType_Filtering;
    WGPUBindGroupLayoutDescriptor sourceDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    sourceDescriptor.entryCount = 3;
    sourceDescriptor.entries = entries;
    sourceLayout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &sourceDescriptor));

    WGPUBindGroupLayout layouts[] = {clipLayout_.get(), sourceLayout_.get()};
    WGPUPipelineLayoutDescriptor layoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layoutDescriptor.bindGroupLayoutCount = 2;
    layoutDescriptor.bindGroupLayouts = layouts;
    layout_ = decltype(layout_)(wgpuDeviceCreatePipelineLayout(device_, &layoutDescriptor));
}

WGPURenderPipeline ProjectionPipelines::pipeline(WGPUTextureFormat format) {
    const uint32_t key = static_cast<uint32_t>(format);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withPipelineDescriptor(
        shader_.get(),
        layout_.get(),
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

void ProjectionPipelines::prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation) {
    const uint32_t key = static_cast<uint32_t>(format);
    if (pipelines_.contains(key) || format == WGPUTextureFormat_Undefined) {
        return;
    }
    if (!withPipelineDescriptor(
            shader_.get(),
            layout_.get(),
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

bool ProjectionPipelines::record(
    FrameEncoder &encoder,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    CompositePipelines &samplers,
    const rendering::SurfaceRef &target,
    const rendering::ProjectionDraw &draw
) {
    const Texture *output = texture(target);
    Texture *sourceTexture = draw.source ? texture(draw.source->surface) : nullptr;
    WGPURenderPipeline projection = output ? pipeline(output->format()) : nullptr;
    if (!projection || !sourceTexture) {
        return false;
    }
    const rendering::RenderContent &source = *draw.source;
    ProjectionParameters parameters;
    parameters.roundedClipCount = static_cast<uint32_t>(source.roundedClips.size());
    parameters.inverseX = draw.inverse[0];
    parameters.inverseY = draw.inverse[1];
    parameters.inverseW = draw.inverse[2];
    parameters.sourceFrame = draw.sourceFrame;
    parameters.atlasRect = draw.atlasRect;
    parameters.sampleRect = draw.sampleRect;
    parameters.clipRect = draw.clipRect;
    parameters.drawableSize = draw.drawableSize;
    // Every clip of the source, in its own scale; a binding is never empty.
    std::vector<RoundedClipData> clips;
    for (const rendering::RoundedClip &clip : source.roundedClips) {
        clips.push_back(roundedClipData(clip));
    }
    if (clips.empty()) {
        clips.emplace_back();
    }
    const UploadAllocation parameterData = uploads.allocate(sizeof(parameters), storageOffsetAlignment);
    const UploadAllocation clipData = uploads.allocate(clips.size() * sizeof(RoundedClipData), storageOffsetAlignment);
    if (!parameterData || !clipData) {
        return false;
    }
    std::memcpy(parameterData.bytes, &parameters, sizeof(parameters));
    std::memcpy(clipData.bytes, clips.data(), clipData.size);

    WGPUBindGroupEntry clipEntry = WGPU_BIND_GROUP_ENTRY_INIT;
    clipEntry.binding = 0;
    clipEntry.buffer = clipData.buffer;
    clipEntry.offset = clipData.offset;
    clipEntry.size = clipData.size;
    WGPUBindGroupDescriptor clipDescriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    clipDescriptor.layout = clipLayout_.get();
    clipDescriptor.entryCount = 1;
    clipDescriptor.entries = &clipEntry;
    auto clipGroup = std::make_shared<BindGroupHandle>(wgpuDeviceCreateBindGroup(device_, &clipDescriptor));

    WGPUBindGroupEntry entries[3] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    entries[0].binding = 0;
    entries[0].buffer = parameterData.buffer;
    entries[0].offset = parameterData.offset;
    entries[0].size = parameterData.size;
    entries[1].binding = 1;
    entries[1].textureView = sourceTexture->view();
    entries[2].binding = 2;
    entries[2].sampler = samplers.sampler(draw.minificationFilter, draw.magnificationFilter, source.mipmapped);
    WGPUBindGroupDescriptor sourceDescriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    sourceDescriptor.layout = sourceLayout_.get();
    sourceDescriptor.entryCount = 3;
    sourceDescriptor.entries = entries;
    auto sourceGroup = std::make_shared<BindGroupHandle>(wgpuDeviceCreateBindGroup(device_, &sourceDescriptor));

    const size_t operation = encoder.beginDraw({target, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
    encoder.addDraw(operation, {source.surface}, [projection, clipGroup, sourceGroup](WGPURenderPassEncoder pass, const DrawTarget &) {
        wgpuRenderPassEncoderSetPipeline(pass, projection);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, clipGroup->get(), 0, nullptr);
        wgpuRenderPassEncoderSetBindGroup(pass, 1, sourceGroup->get(), 0, nullptr);
        wgpuRenderPassEncoderDraw(pass, 4, 1, 0, 0);
    });
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::webgpu
