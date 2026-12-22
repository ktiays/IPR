//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/PathField.h"
#include "WebGPU/ShaderSources.h"
#include <cstring>
#include <memory>
#include <type_traits>

namespace ipr::webgpu {

static_assert(std::is_trivially_copyable_v<path::PathSegment>);
static_assert(sizeof(path::PathSegment) == 24, "WGSL's storage layout of PathSegment");
static_assert(offsetof(path::PathSegment, b) == 8 && offsetof(path::PathSegment, set) == 16);
static_assert(static_cast<uint32_t>(path::FieldSet::Fill) == 1 && static_cast<uint32_t>(path::FieldSet::Stroke) == 2);

namespace {

constexpr uint32_t kTileSize = 16;
/// `copyBufferToTexture` rows are a multiple of 256 bytes.
constexpr uint32_t kRowAlignment = 256;

/// The kernel's `outputFormat` for an atlas format, or -1.
int outputFormat(WGPUTextureFormat format) {
    switch (format) {
        case WGPUTextureFormat_BGRA8Unorm:
            return 0;
        case WGPUTextureFormat_RGBA16Unorm:
            return 1;
        case WGPUTextureFormat_RGBA16Float:
            return 2;
        default:
            return -1;
    }
}

} // namespace

PathFieldRasterizer::PathFieldRasterizer(WGPUDevice device) : device_(device) {
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = stringView(kPathFieldShader);
    WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shaderDescriptor.nextInChain = &source.chain;
    shaderDescriptor.label = stringView("IPR path field");
    shader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shaderDescriptor));

    WGPUBindGroupLayoutEntry entries[3] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    for (uint32_t binding = 0; binding < 3; ++binding) {
        entries[binding].binding = binding;
        entries[binding].visibility = WGPUShaderStage_Compute;
        entries[binding].buffer.type = binding == 2 ? WGPUBufferBindingType_Storage : WGPUBufferBindingType_ReadOnlyStorage;
    }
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

bool PathFieldRasterizer::supportsFormat(WGPUTextureFormat format) {
    return outputFormat(format) >= 0;
}

void PathFieldRasterizer::prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation) {
    const int output = outputFormat(format);
    if (output < 0) {
        return;
    }
    if (!shader_ || !pipelineLayout_) {
        preparation.noteFailure();
        return;
    }
    const size_t slot = static_cast<size_t>(output);
    if (pipelines_[slot]) {
        return;
    }
    WGPUConstantEntry constant = WGPU_CONSTANT_ENTRY_INIT;
    constant.key = stringView("outputFormat");
    constant.value = static_cast<double>(output);
    WGPUComputePipelineDescriptor descriptor = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView("IPR path field");
    descriptor.layout = pipelineLayout_.get();
    descriptor.compute.module = shader_.get();
    descriptor.compute.entryPoint = stringView("pathFieldKernel");
    descriptor.compute.constantCount = 1;
    descriptor.compute.constants = &constant;
    preparation.createComputePipeline(descriptor, [this, slot](ComputePipelineHandle handle) {
        if (!pipelines_[slot]) {
            pipelines_[slot] = std::move(handle);
        }
    });
}

WGPUComputePipeline PathFieldRasterizer::pipeline(WGPUTextureFormat format) {
    const int output = outputFormat(format);
    if (output < 0 || !shader_ || !pipelineLayout_) {
        return nullptr;
    }
    auto &pipeline = pipelines_[static_cast<size_t>(output)];
    if (!pipeline) {
        WGPUConstantEntry constant = WGPU_CONSTANT_ENTRY_INIT;
        constant.key = stringView("outputFormat");
        constant.value = static_cast<double>(output);
        WGPUComputePipelineDescriptor descriptor = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        descriptor.label = stringView("IPR path field");
        descriptor.layout = pipelineLayout_.get();
        descriptor.compute.module = shader_.get();
        descriptor.compute.entryPoint = stringView("pathFieldKernel");
        descriptor.compute.constantCount = 1;
        descriptor.compute.constants = &constant;
        pipeline = decltype(pipelines_)::value_type(wgpuDeviceCreateComputePipeline(device_, &descriptor));
    }
    return pipeline.get();
}

bool PathFieldRasterizer::record(
    FrameEncoder &encoder,
    UploadArena &uploads,
    UploadArena &scratch,
    uint32_t storageOffsetAlignment,
    std::span<const path::PathSegment> segments,
    PathFieldParameters parameters,
    const rendering::SurfaceRef &target,
    uint32_t x,
    uint32_t y
) {
    const Texture *destination = texture(target);
    WGPUComputePipeline computePipeline = destination ? pipeline(destination->format()) : nullptr;
    if (!computePipeline || parameters.width == 0 || parameters.height == 0) {
        return false;
    }
    const uint32_t texelBytes = outputFormat(destination->format()) == 0 ? 4 : 8;
    const uint32_t rowBytes = (parameters.width * texelBytes + kRowAlignment - 1) / kRowAlignment * kRowAlignment;
    parameters.rowTexels = rowBytes / texelBytes;
    parameters.segmentCount = static_cast<uint32_t>(segments.size());

    const UploadAllocation parameterData = uploads.allocate(sizeof(PathFieldParameters), storageOffsetAlignment);
    // A binding is never empty: an empty path still writes zero coverage to every texel.
    const uint64_t segmentBytes = std::max<size_t>(segments.size(), 1) * sizeof(path::PathSegment);
    const UploadAllocation segmentData = uploads.allocate(segmentBytes, storageOffsetAlignment);
    const UploadAllocation rows = scratch.allocate(static_cast<uint64_t>(rowBytes) * parameters.height, storageOffsetAlignment);
    if (!parameterData || !segmentData || !rows) {
        return false;
    }
    std::memcpy(parameterData.bytes, &parameters, sizeof(parameters));
    std::memset(segmentData.bytes, 0, segmentBytes);
    if (!segments.empty()) {
        std::memcpy(segmentData.bytes, segments.data(), segments.size() * sizeof(path::PathSegment));
    }

    WGPUBindGroupEntry entries[3] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    const UploadAllocation *bound[3] = {&parameterData, &segmentData, &rows};
    for (uint32_t binding = 0; binding < 3; ++binding) {
        entries[binding].binding = binding;
        entries[binding].buffer = bound[binding]->buffer;
        entries[binding].offset = bound[binding]->offset;
        entries[binding].size = bound[binding]->size;
    }
    WGPUBindGroupDescriptor bindGroupDescriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bindGroupDescriptor.layout = layout_.get();
    bindGroupDescriptor.entryCount = 3;
    bindGroupDescriptor.entries = entries;
    auto bindGroup = std::make_shared<BindGroupHandle>(wgpuDeviceCreateBindGroup(device_, &bindGroupDescriptor));

    // The kernel bins per 16 × 16 tile in workgroup memory, so the workgroup shape is fixed.
    const uint32_t groupsX = (parameters.width + kTileSize - 1) / kTileSize;
    const uint32_t groupsY = (parameters.height + kTileSize - 1) / kTileSize;
    encoder.addComputeDispatch({}, {}, [computePipeline, bindGroup, groupsX, groupsY](WGPUComputePassEncoder pass) {
        wgpuComputePassEncoderSetPipeline(pass, computePipeline);
        wgpuComputePassEncoderSetBindGroup(pass, 0, bindGroup->get(), 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass, groupsX, groupsY, 1);
    });
    const uint32_t width = parameters.width;
    const uint32_t height = parameters.height;
    WGPUBuffer buffer = rows.buffer;
    const uint64_t offset = rows.offset;
    WGPUTexture slot = destination->texture();
    encoder.appendNativeBlit({}, {target}, [buffer, offset, rowBytes, width, height, slot, x, y](WGPUCommandEncoder commands) {
        WGPUTexelCopyBufferInfo source = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        source.buffer = buffer;
        source.layout.offset = offset;
        source.layout.bytesPerRow = rowBytes;
        source.layout.rowsPerImage = height;
        WGPUTexelCopyTextureInfo copyDestination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        copyDestination.texture = slot;
        copyDestination.origin = {x, y, 0};
        const WGPUExtent3D extent = {width, height, 1};
        wgpuCommandEncoderCopyBufferToTexture(commands, &source, &copyDestination, &extent);
    });
    return true;
}

} // namespace ipr::webgpu
