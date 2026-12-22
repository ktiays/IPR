//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/MipmapGenerator.h"
#include "WebGPU/ShaderSources.h"

namespace ipr::webgpu {

namespace {

template <typename Action>
bool withPipelineDescriptor(
    WGPUShaderModule shader,
    WGPUPipelineLayout pipelineLayout,
    WGPUTextureFormat format,
    Action &&action
) {
    if (!shader || !pipelineLayout || format == WGPUTextureFormat_Undefined) {
        return false;
    }
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = shader;
    fragment.entryPoint = stringView("fragmentMain");
    fragment.targetCount = 1;
    fragment.targets = &target;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView("IPR mipmap generation");
    descriptor.layout = pipelineLayout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView("vertexMain");
    descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragment;
    action(descriptor);
    return true;
}

} // namespace

MipmapGenerator::MipmapGenerator(WGPUDevice device) : device_(device) {
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = stringView(kMipmapShader);
    WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shaderDescriptor.nextInChain = &source.chain;
    shaderDescriptor.label = stringView("IPR mipmap generation");
    shader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shaderDescriptor));

    // Unfilterable float accepts every float format, filterable or not.
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = 0;
    entry.visibility = WGPUShaderStage_Fragment;
    entry.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    entry.texture.viewDimension = WGPUTextureViewDimension_2D;
    entry.texture.multisampled = false;
    WGPUBindGroupLayoutDescriptor layoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    layoutDescriptor.entryCount = 1;
    layoutDescriptor.entries = &entry;
    bindGroupLayout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &layoutDescriptor));

    WGPUBindGroupLayout layouts[] = {bindGroupLayout_.get()};
    WGPUPipelineLayoutDescriptor pipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pipelineLayoutDescriptor.bindGroupLayoutCount = 1;
    pipelineLayoutDescriptor.bindGroupLayouts = layouts;
    pipelineLayout_ = decltype(pipelineLayout_)(wgpuDeviceCreatePipelineLayout(device_, &pipelineLayoutDescriptor));
}

bool MipmapGenerator::prepare(WGPUTextureFormat format) {
    return pipeline(format) != nullptr;
}

void MipmapGenerator::prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation) {
    const uint32_t key = static_cast<uint32_t>(format);
    if (pipelines_.contains(key) || format == WGPUTextureFormat_Undefined) {
        return;
    }
    if (!withPipelineDescriptor(
            shader_.get(),
            pipelineLayout_.get(),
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

WGPURenderPipeline MipmapGenerator::pipeline(WGPUTextureFormat format) {
    const uint32_t key = static_cast<uint32_t>(format);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withPipelineDescriptor(
        shader_.get(),
        pipelineLayout_.get(),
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

bool MipmapGenerator::encode(WGPUCommandEncoder encoder, Texture &texture) {
    constexpr WGPUTextureUsage kRequired = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment;
    if (texture.mipLevelCount() < 2 || (texture.usage() & kRequired) != kRequired) {
        return false;
    }
    WGPURenderPipeline levelPipeline = pipeline(texture.format());
    if (!levelPipeline) {
        return false;
    }
    for (uint32_t level = 1; level < texture.mipLevelCount(); ++level) {
        BindGroupKey key;
        key.layout = reinterpret_cast<uintptr_t>(bindGroupLayout_.get());
        key.words[0] = texture.id();
        key.words[1] = level - 1;
        auto bindGroup = bindGroups_.get(device_, bindGroupLayout_.get(), key, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
            entries[0] = WGPU_BIND_GROUP_ENTRY_INIT;
            entries[0].binding = 0;
            entries[0].textureView = texture.levelView(level - 1);
            return 1;
        });
        if (!bindGroup) {
            return false;
        }

        WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        attachment.view = texture.levelView(level);
        attachment.loadOp = WGPULoadOp_Clear;
        attachment.storeOp = WGPUStoreOp_Store;
        attachment.clearValue = {0, 0, 0, 0};
        WGPURenderPassDescriptor passDescriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        passDescriptor.colorAttachmentCount = 1;
        passDescriptor.colorAttachments = &attachment;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &passDescriptor);
        wgpuRenderPassEncoderSetPipeline(pass, levelPipeline);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, bindGroup->get(), 0, nullptr);
        wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }
    return true;
}

} // namespace ipr::webgpu
