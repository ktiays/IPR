//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/MeshDraw.h"
#include "WebGPU/PixelFormat.h"
#include "WebGPU/ShaderSources.h"
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ipr::webgpu {

namespace {

template <typename Action>
bool withPipelineDescriptor(
    WGPUDevice device,
    WGPUShaderModule shader,
    WGPUPipelineLayout layout,
    WGPUTextureFormat format,
    Action &&action
) {
    if (!shader || !layout || format == WGPUTextureFormat_Undefined || !supportsBlending(device, format)) {
        return false;
    }
    // Premultiplied source over, as Metal's mesh pipeline blends.
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    blend.color.operation = WGPUBlendOperation_Add;
    blend.color.srcFactor = WGPUBlendFactor_One;
    blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    blend.alpha.operation = WGPUBlendOperation_Add;
    blend.alpha.srcFactor = WGPUBlendFactor_One;
    blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.blend = &blend;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = shader;
    fragment.entryPoint = stringView("meshDrawFragment");
    fragment.targetCount = 1;
    fragment.targets = &target;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView("IPR mesh");
    descriptor.layout = layout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView("meshDrawVertex");
    descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragment;
    action(descriptor);
    return true;
}

} // namespace

MeshPipelines::MeshPipelines(WGPUDevice device) : device_(device) {
    const std::string code = kMeshDrawShader;
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = {code.data(), code.size()};
    WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shaderDescriptor.nextInChain = &source.chain;
    shaderDescriptor.label = stringView("IPR mesh");
    shader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shaderDescriptor));

    WGPUBindGroupLayoutEntry entries[4] = {
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
    };
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[0].buffer.minBindingSize = sizeof(MeshParameters);
    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Vertex;
    entries[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[1].buffer.minBindingSize = sizeof(MeshVertexData);
    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Fragment;
    entries[2].texture.sampleType = WGPUTextureSampleType_Float;
    entries[2].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[3].binding = 3;
    entries[3].visibility = WGPUShaderStage_Fragment;
    entries[3].sampler.type = WGPUSamplerBindingType_Filtering;
    WGPUBindGroupLayoutDescriptor bindingDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    bindingDescriptor.entryCount = 4;
    bindingDescriptor.entries = entries;
    bindingLayout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &bindingDescriptor));

    WGPUBindGroupLayout layouts[] = {bindingLayout_.get()};
    WGPUPipelineLayoutDescriptor layoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layoutDescriptor.bindGroupLayoutCount = 1;
    layoutDescriptor.bindGroupLayouts = layouts;
    layout_ = decltype(layout_)(wgpuDeviceCreatePipelineLayout(device_, &layoutDescriptor));
}

WGPURenderPipeline MeshPipelines::pipeline(WGPUTextureFormat format) {
    const uint32_t key = static_cast<uint32_t>(format);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withPipelineDescriptor(
        device_,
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

void MeshPipelines::prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation) {
    const uint32_t key = static_cast<uint32_t>(format);
    if (pipelines_.contains(key) || format == WGPUTextureFormat_Undefined || !supportsBlending(device_, format)) {
        return;
    }
    if (!withPipelineDescriptor(
            device_,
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

bool MeshPipelines::record(
    FrameEncoder &encoder,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    CompositePipelines &samplers,
    const rendering::SurfaceRef &target,
    const rendering::MeshDraw &draw
) {
    const Texture *output = texture(target);
    Texture *sourceTexture = draw.source ? texture(draw.source->surface) : nullptr;
    WGPURenderPipeline mesh = output ? pipeline(output->format()) : nullptr;
    const auto &triangles = draw.geometry.vertices;
    if (!mesh || !sourceTexture || triangles.empty()) {
        return false;
    }
    MeshParameters parameters;
    for (size_t column = 0; column < 4; ++column) {
        for (size_t row = 0; row < 4; ++row) {
            parameters.matrix[column][row] = draw.geometry.matrix[4 * column + row];
        }
    }
    parameters.textureClamp = draw.textureClamp;
    for (size_t index = 0; index < draw.clipPlaneCount; ++index) {
        const auto &plane = draw.clipPlanes[index];
        parameters.clipPlanes[index] = {plane[0], plane[1], plane[2], 0};
    }
    parameters.clipPlaneCount = draw.clipPlaneCount;
    std::vector<MeshVertexData> vertices(triangles.size());
    for (size_t index = 0; index < triangles.size(); ++index) {
        vertices[index].position = triangles[index].position;
        vertices[index].texcoord = triangles[index].texcoord;
    }
    const UploadAllocation parameterData = uploads.allocate(sizeof(parameters), storageOffsetAlignment);
    const UploadAllocation vertexData = uploads.allocate(vertices.size() * sizeof(MeshVertexData), storageOffsetAlignment);
    if (!parameterData || !vertexData) {
        return false;
    }
    std::memcpy(parameterData.bytes, &parameters, sizeof(parameters));
    std::memcpy(vertexData.bytes, vertices.data(), vertexData.size);

    WGPUBindGroupEntry entries[4] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    entries[0].binding = 0;
    entries[0].buffer = parameterData.buffer;
    entries[0].offset = parameterData.offset;
    entries[0].size = parameterData.size;
    entries[1].binding = 1;
    entries[1].buffer = vertexData.buffer;
    entries[1].offset = vertexData.offset;
    entries[1].size = vertexData.size;
    entries[2].binding = 2;
    entries[2].textureView = sourceTexture->view();
    entries[3].binding = 3;
    entries[3].sampler = samplers.sampler(draw.minificationFilter, draw.magnificationFilter, false);
    WGPUBindGroupDescriptor descriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    descriptor.layout = bindingLayout_.get();
    descriptor.entryCount = 4;
    descriptor.entries = entries;
    auto group = std::make_shared<BindGroupHandle>(wgpuDeviceCreateBindGroup(device_, &descriptor));

    const uint32_t vertexCount = static_cast<uint32_t>(vertices.size());
    const std::array<float, 2> size = draw.drawableSize;
    const std::array<uint32_t, 4> scissor = {
        static_cast<uint32_t>(draw.scissor[0]),
        static_cast<uint32_t>(draw.scissor[1]),
        static_cast<uint32_t>(draw.scissor[2] - draw.scissor[0]),
        static_cast<uint32_t>(draw.scissor[3] - draw.scissor[1]),
    };
    const size_t operation = encoder.beginDraw({target, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
    encoder.addDraw(operation, {draw.source->surface}, [mesh, group, vertexCount, size, scissor](WGPURenderPassEncoder pass, const DrawTarget &) {
        wgpuRenderPassEncoderSetPipeline(pass, mesh);
        // The clip space covers the draw's pixels, not the pool's padding.
        wgpuRenderPassEncoderSetViewport(pass, 0, 0, size[0], size[1], 0, 1);
        wgpuRenderPassEncoderSetScissorRect(pass, scissor[0], scissor[1], scissor[2], scissor[3]);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, group->get(), 0, nullptr);
        wgpuRenderPassEncoderDraw(pass, vertexCount, 1, 0, 0);
    });
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::webgpu
