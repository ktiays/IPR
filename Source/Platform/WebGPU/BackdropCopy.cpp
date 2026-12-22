//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/BackdropCopy.h"
#include "WebGPU/ShaderSources.h"
#include "WebGPU/Texture.h"
#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace ipr::webgpu {

namespace {

// `Shaders/BackdropCopy.wgsl`'s structures in WGSL's storage layout.
struct BackdropCopyVertex {
    std::array<float, 2> position{};
    std::array<float, 2> texcoord{};
};
static_assert(sizeof(BackdropCopyVertex) == 16, "WGSL's storage layout of BackdropCopyVertex");
static_assert(sizeof(rendering::BackdropCopyVertex) == sizeof(BackdropCopyVertex), "Core's vertex is the shader's");

struct BackdropCopyUniforms {
    std::array<float, 2> targetSize{};
    std::array<float, 2> sourceSize{};
    std::array<std::array<float, 4>, 4> offsets{};
    std::array<float, 4> weights{};
};
static_assert(sizeof(BackdropCopyUniforms) == 96, "WGSL's storage layout of BackdropCopyUniforms");

UploadAllocation upload(UploadArena &uploads, uint32_t alignment, const void *bytes, size_t size) {
    const UploadAllocation allocation = uploads.allocate((size + 15) & ~size_t{15}, alignment);
    if (allocation) {
        std::memset(allocation.bytes, 0, allocation.size);
        std::memcpy(allocation.bytes, bytes, size);
    }
    return allocation;
}

template <typename Action>
bool withPipelineDescriptor(
    WGPUShaderModule shader,
    WGPUPipelineLayout pipelineLayout,
    rendering::BackdropDownsampleMode mode,
    WGPUTextureFormat format,
    Action &&action
) {
    if (!shader || !pipelineLayout || format == WGPUTextureFormat_Undefined) {
        return false;
    }
    const char *fragment = mode == rendering::BackdropDownsampleMode::None ? "backdropCopyFragment"
        : mode == rendering::BackdropDownsampleMode::FourTaps              ? "backdropDownsample4Fragment"
                                                                           : "backdropDownsample8Fragment";
    WGPUVertexAttribute attributes[2];
    for (uint32_t index = 0; index < 2; ++index) {
        attributes[index] = WGPU_VERTEX_ATTRIBUTE_INIT;
        attributes[index].shaderLocation = index;
        attributes[index].format = WGPUVertexFormat_Float32x2;
        attributes[index].offset = index * 8;
    }
    WGPUVertexBufferLayout vertexBuffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    vertexBuffer.stepMode = WGPUVertexStepMode_Vertex;
    vertexBuffer.arrayStride = sizeof(BackdropCopyVertex);
    vertexBuffer.attributeCount = 2;
    vertexBuffer.attributes = attributes;
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragmentState = WGPU_FRAGMENT_STATE_INIT;
    fragmentState.module = shader;
    fragmentState.entryPoint = stringView(fragment);
    fragmentState.targetCount = 1;
    fragmentState.targets = &target;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView(fragment);
    descriptor.layout = pipelineLayout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView("backdropCopyVertex");
    descriptor.vertex.bufferCount = 1;
    descriptor.vertex.buffers = &vertexBuffer;
    descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragmentState;
    action(descriptor);
    return true;
}

} // namespace

BackdropCopyPipelines::BackdropCopyPipelines(WGPUDevice device) : device_(device) {
    const std::string code = kBackdropCopyShader;
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = {code.data(), code.size()};
    WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shaderDescriptor.nextInChain = &source.chain;
    shaderDescriptor.label = stringView("IPR backdrop copy");
    shader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shaderDescriptor));

    WGPUSamplerDescriptor samplerDescriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
    samplerDescriptor.addressModeU = WGPUAddressMode_ClampToEdge;
    samplerDescriptor.addressModeV = WGPUAddressMode_ClampToEdge;
    samplerDescriptor.minFilter = WGPUFilterMode_Linear;
    samplerDescriptor.magFilter = WGPUFilterMode_Linear;
    linear_ = SamplerHandle(wgpuDeviceCreateSampler(device_, &samplerDescriptor));
    samplerDescriptor.minFilter = WGPUFilterMode_Nearest;
    samplerDescriptor.magFilter = WGPUFilterMode_Nearest;
    nearest_ = SamplerHandle(wgpuDeviceCreateSampler(device_, &samplerDescriptor));

    WGPUBindGroupLayoutEntry entries[3];
    for (uint32_t index = 0; index < 3; ++index) {
        entries[index] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entries[index].binding = index;
    }
    entries[0].visibility = WGPUShaderStage_Fragment;
    entries[0].texture.sampleType = WGPUTextureSampleType_Float;
    entries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[1].visibility = WGPUShaderStage_Fragment;
    entries[1].sampler.type = WGPUSamplerBindingType_Filtering;
    entries[2].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[2].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[2].buffer.hasDynamicOffset = true;
    WGPUBindGroupLayoutDescriptor layoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    layoutDescriptor.entryCount = 3;
    layoutDescriptor.entries = entries;
    layout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &layoutDescriptor));
    WGPUBindGroupLayout layouts[] = {layout_.get()};
    WGPUPipelineLayoutDescriptor pipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pipelineLayoutDescriptor.bindGroupLayoutCount = 1;
    pipelineLayoutDescriptor.bindGroupLayouts = layouts;
    pipelineLayout_ = decltype(pipelineLayout_)(wgpuDeviceCreatePipelineLayout(device_, &pipelineLayoutDescriptor));
}

WGPURenderPipeline BackdropCopyPipelines::pipeline(rendering::BackdropDownsampleMode mode, WGPUTextureFormat format) {
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(mode);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withPipelineDescriptor(
        shader_.get(),
        pipelineLayout_.get(),
        mode,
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

void BackdropCopyPipelines::prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation) {
    if (format == WGPUTextureFormat_Undefined) {
        return;
    }
    for (const rendering::BackdropDownsampleMode mode : {
             rendering::BackdropDownsampleMode::None,
             rendering::BackdropDownsampleMode::FourTaps,
             rendering::BackdropDownsampleMode::SixteenTaps,
         }) {
        const uint64_t key = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(mode);
        if (pipelines_.contains(key)) {
            continue;
        }
        if (!withPipelineDescriptor(
                shader_.get(),
                pipelineLayout_.get(),
                mode,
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

bool BackdropCopyPipelines::record(
    FrameEncoder &encoder,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    const rendering::BackdropCopy &copy
) {
    Texture *source = texture(copy.source);
    const Texture *surface = texture(copy.surface);
    if (copy.form != rendering::BackdropCopyForm::Render || !source || !surface) {
        return false;
    }
    WGPURenderPipeline pass = pipeline(copy.mode, surface->format());
    if (!pass) {
        return false;
    }
    std::shared_ptr<BindGroupHandle> bindGroup;
    UploadAllocation vertexData;
    uint32_t uniformOffset = 0;
    const uint32_t vertexCount = static_cast<uint32_t>(copy.vertices.size());
    if (vertexCount > 0) {
        BackdropCopyUniforms uniforms;
        uniforms.targetSize = copy.targetSize;
        uniforms.sourceSize = copy.sourceSize;
        for (size_t index = 0; index < 4; ++index) {
            uniforms.offsets[index] = {copy.offsets[index][0], copy.offsets[index][1], 0, 0};
        }
        uniforms.weights = copy.weights;
        vertexData = upload(uploads, 4, copy.vertices.data(), copy.vertices.size() * sizeof(BackdropCopyVertex));
        const UploadAllocation uniformData = upload(uploads, storageOffsetAlignment, &uniforms, sizeof(uniforms));
        if (!vertexData || !uniformData) {
            return false;
        }
        uniformOffset = static_cast<uint32_t>(uniformData.offset);
        const bool isLinear = copy.filter == ContentFilter::Linear;
        BindGroupKey key;
        key.layout = reinterpret_cast<uintptr_t>(layout_.get());
        key.words[0] = source->id();
        key.words[1] = isLinear ? 1 : 0;
        key.words[2] = uniformData.bufferId;
        key.words[3] = uniformData.size;
        bindGroup = bindGroups_.get(device_, layout_.get(), key, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
            for (uint32_t index = 0; index < 3; ++index) {
                entries[index] = WGPU_BIND_GROUP_ENTRY_INIT;
                entries[index].binding = index;
            }
            entries[0].textureView = source->view();
            entries[1].sampler = isLinear ? linear_.get() : nearest_.get();
            entries[2].buffer = uniformData.buffer;
            entries[2].offset = 0;
            entries[2].size = uniformData.size;
            return 3;
        });
        if (!bindGroup) {
            return false;
        }
    }
    const auto load = copy.updateBounds ? rendering::LoadAction::load : rendering::LoadAction::clear;
    const size_t operation =
        encoder.beginDraw({copy.surface, load, rendering::StoreAction::store, {0, 0, 0, 0}});
    if (bindGroup) {
        const WGPUBuffer vertexBuffer = vertexData.buffer;
        const uint64_t vertexOffset = vertexData.offset;
        const uint64_t vertexSize = vertexData.size;
        encoder.addDraw(
            operation,
            {copy.source},
            [pass,
             bindGroup,
             vertexBuffer,
             vertexOffset,
             vertexSize,
             uniformOffset,
             vertexCount,
             clip = copy.updateBounds](WGPURenderPassEncoder encoder, const DrawTarget &) {
                if (clip) {
                    wgpuRenderPassEncoderSetScissorRect(encoder, clip->x, clip->y, clip->width, clip->height);
                }
                wgpuRenderPassEncoderSetPipeline(encoder, pass);
                wgpuRenderPassEncoderSetVertexBuffer(encoder, 0, vertexBuffer, vertexOffset, vertexSize);
                wgpuRenderPassEncoderSetBindGroup(encoder, 0, bindGroup->get(), 1, &uniformOffset);
                wgpuRenderPassEncoderDraw(encoder, vertexCount, 1, 0, 0);
            }
        );
    }
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::webgpu
