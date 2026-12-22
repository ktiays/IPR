//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/Filters/FilterPipelines.h"
#include "Rendering/RectGeometry.h"
#include "WebGPU/ShaderSources.h"
#include "WebGPU/Texture.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>

namespace ipr::webgpu {

namespace {

constexpr const char *kFragments[] = {
    "colorMatrixFragment",
    "opacityPairFragment",
    "alphaThresholdFragment",
    "alphaSmoothThresholdFragment",
    "displacementMapFragment",
    "vibrantColorMatrixFragment",
    "luminanceCurveMapFragment",
    "chromaticAberrationFragment",
    "luminanceColorMapFragment",
    "luminanceCurveColorMatrixFragment",
};

template <typename Action>
bool withPipelineDescriptor(
    WGPUShaderModule shader,
    WGPUPipelineLayout pipelineLayout,
    uint32_t index,
    WGPUTextureFormat format,
    Action &&action
) {
    if (!shader || !pipelineLayout || format == WGPUTextureFormat_Undefined) {
        return false;
    }
    // Filters replace the color in their output region without blending.
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = shader;
    fragment.entryPoint = stringView(kFragments[index]);
    fragment.targetCount = 1;
    fragment.targets = &target;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView(kFragments[index]);
    descriptor.layout = pipelineLayout;
    descriptor.vertex.module = shader;
    const bool drawsColorRegion = index == static_cast<uint32_t>(FilterPipelines::Kind::luminanceCurveColorMatrix);
    descriptor.vertex.entryPoint = stringView(drawsColorRegion ? "luminanceCurveColorMatrixVertex" : "filterVertex");
    descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragment;
    action(descriptor);
    return true;
}

} // namespace

bool inputRegion(const rendering::RenderContent &content, double renderScale, InputRegionData &region) {
    const Rect &frame = content.frame;
    const Rect &atlas = content.atlasRect;
    const Rect &sample = content.sampleRect;
    const auto minX = [](const Rect &rect) { return std::min(rect.origin.x, rect.origin.x + rect.size.width); };
    const auto minY = [](const Rect &rect) { return std::min(rect.origin.y, rect.origin.y + rect.size.height); };
    const auto maxX = [](const Rect &rect) { return std::max(rect.origin.x, rect.origin.x + rect.size.width); };
    const auto maxY = [](const Rect &rect) { return std::max(rect.origin.y, rect.origin.y + rect.size.height); };
    region.frameMin = {static_cast<float>(minX(frame) * renderScale), static_cast<float>(minY(frame) * renderScale)};
    region.frameMax = {static_cast<float>(maxX(frame) * renderScale), static_cast<float>(maxY(frame) * renderScale)};
    region.atlasRect = {static_cast<float>(minX(atlas)), static_cast<float>(minY(atlas)), static_cast<float>(maxX(atlas)),
        static_cast<float>(maxY(atlas))};
    region.sampleRect = {static_cast<float>(minX(sample)), static_cast<float>(minY(sample)), static_cast<float>(maxX(sample)),
        static_cast<float>(maxY(sample))};
    return std::fabs(frame.size.width) * renderScale > 0 && std::fabs(frame.size.height) * renderScale > 0;
}

FilterPipelines::FilterPipelines(WGPUDevice device) : device_(device) {
    // The module's early returns precede samples taken at an explicit level, which need no derivatives;
    // the directive keeps the color operation's shared functions free of the analysis too.
    const std::string code = std::string("diagnostic(off, derivative_uniformity);\n") + kSamplingShader + kAnalyticImageShader +
        kColorOperationShader + kFiltersShader;
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = {code.data(), code.size()};
    WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shaderDescriptor.nextInChain = &source.chain;
    shaderDescriptor.label = stringView("IPR filters");
    shader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shaderDescriptor));

    // Clamp-to-edge linear sampling of level 0 (Metal's `sampler(false)`).
    WGPUSamplerDescriptor samplerDescriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
    samplerDescriptor.addressModeU = WGPUAddressMode_ClampToEdge;
    samplerDescriptor.addressModeV = WGPUAddressMode_ClampToEdge;
    samplerDescriptor.minFilter = WGPUFilterMode_Linear;
    samplerDescriptor.magFilter = WGPUFilterMode_Linear;
    sampler_ = SamplerHandle(wgpuDeviceCreateSampler(device_, &samplerDescriptor));

    // Each pass binds the two inputs, the sampler and its own parameters at binding 3 + kind.
    for (uint32_t kind = 0; kind < kKindCount; ++kind) {
        WGPUBindGroupLayoutEntry entries[4];
        for (uint32_t index = 0; index < 4; ++index) {
            entries[index] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
            entries[index].binding = index;
            entries[index].visibility = WGPUShaderStage_Fragment;
        }
        entries[0].texture.sampleType = WGPUTextureSampleType_Float;
        entries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
        entries[1].texture.sampleType = WGPUTextureSampleType_Float;
        entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
        entries[2].sampler.type = WGPUSamplerBindingType_Filtering;
        entries[3].binding = 3 + kind;
        if (kind == static_cast<uint32_t>(Kind::luminanceCurveColorMatrix)) {
            entries[3].visibility |= WGPUShaderStage_Vertex;
        }
        entries[3].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        entries[3].buffer.hasDynamicOffset = true;
        WGPUBindGroupLayoutDescriptor layoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        layoutDescriptor.entryCount = 4;
        layoutDescriptor.entries = entries;
        layouts_[kind] = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &layoutDescriptor));
        WGPUBindGroupLayout layouts[] = {layouts_[kind].get()};
        WGPUPipelineLayoutDescriptor pipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pipelineLayoutDescriptor.bindGroupLayoutCount = 1;
        pipelineLayoutDescriptor.bindGroupLayouts = layouts;
        pipelineLayouts_[kind] = decltype(pipelineLayouts_)::value_type(wgpuDeviceCreatePipelineLayout(device_, &pipelineLayoutDescriptor));
    }
}

WGPURenderPipeline FilterPipelines::pipeline(Kind kind, WGPUTextureFormat format) {
    const uint32_t index = static_cast<uint32_t>(kind);
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | index;
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withPipelineDescriptor(
        shader_.get(),
        pipelineLayouts_[index].get(),
        index,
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

void FilterPipelines::prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation) {
    if (format == WGPUTextureFormat_Undefined) {
        return;
    }
    for (uint32_t index = 0; index < kKindCount; ++index) {
        const uint64_t key = (static_cast<uint64_t>(format) << 8) | index;
        if (pipelines_.contains(key)) {
            continue;
        }
        if (!withPipelineDescriptor(
                shader_.get(),
                pipelineLayouts_[index].get(),
                index,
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

bool FilterPipelines::record(
    Kind kind,
    FrameEncoder &encoder,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    const rendering::SurfaceRef &output,
    const rendering::SurfaceRef &input,
    const rendering::SurfaceRef &secondary,
    std::span<const uint8_t> parameters
) {
    const Texture *target = texture(output);
    Texture *inputTexture = texture(input);
    Texture *secondaryTexture = secondary ? texture(secondary) : inputTexture;
    WGPURenderPipeline pass = target ? pipeline(kind, target->format()) : nullptr;
    if (!pass || !inputTexture || !secondaryTexture) {
        return false;
    }
    const UploadAllocation parameterData = uploads.allocate((parameters.size() + 15) & ~size_t{15}, storageOffsetAlignment);
    if (!parameterData) {
        return false;
    }
    std::memset(parameterData.bytes, 0, parameterData.size);
    std::memcpy(parameterData.bytes, parameters.data(), parameters.size());
    const uint32_t index = static_cast<uint32_t>(kind);
    BindGroupKey key;
    key.layout = reinterpret_cast<uintptr_t>(layouts_[index].get());
    key.words[0] = inputTexture->id();
    key.words[1] = secondaryTexture->id();
    key.words[2] = parameterData.bufferId;
    key.words[3] = parameterData.size;
    auto bindGroup = bindGroups_.get(device_, layouts_[index].get(), key, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
        for (uint32_t entry = 0; entry < 4; ++entry) {
            entries[entry] = WGPU_BIND_GROUP_ENTRY_INIT;
            entries[entry].binding = entry;
        }
        entries[0].textureView = inputTexture->view();
        entries[1].textureView = secondaryTexture->view();
        entries[2].sampler = sampler_.get();
        entries[3].binding = 3 + index;
        entries[3].buffer = parameterData.buffer;
        entries[3].offset = 0;
        entries[3].size = parameterData.size;
        return 4;
    });
    if (!bindGroup) {
        return false;
    }
    const uint32_t dynamicOffset = static_cast<uint32_t>(parameterData.offset);
    const size_t operation = encoder.beginDraw({output, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
    encoder.addDraw(operation, {input, secondary}, [pass, bindGroup, dynamicOffset](WGPURenderPassEncoder encoder, const DrawTarget &) {
        wgpuRenderPassEncoderSetPipeline(encoder, pass);
        wgpuRenderPassEncoderSetBindGroup(encoder, 0, bindGroup->get(), 1, &dynamicOffset);
        wgpuRenderPassEncoderDraw(encoder, 4, 1, 0, 0);
    });
    encoder.endDraw(operation);
    return true;
}

bool FilterPipelines::recordBatch(
    Kind kind,
    FrameEncoder &encoder,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment,
    const rendering::SurfaceRef &output,
    std::span<const BatchItem> items
) {
    if (items.empty()) {
        return false;
    }
    const Texture *target = texture(output);
    WGPURenderPipeline pass = target ? pipeline(kind, target->format()) : nullptr;
    if (!pass) {
        return false;
    }
    struct PreparedDraw {
        std::shared_ptr<BindGroupHandle> bindGroup;
        uint32_t dynamicOffset = 0;
        std::array<uint32_t, 4> viewport{};
    };
    const uint32_t index = static_cast<uint32_t>(kind);
    const uint32_t targetWidth = target->width();
    const uint32_t targetHeight = target->height();
    std::vector<PreparedDraw> prepared;
    prepared.reserve(items.size());
    std::vector<rendering::SurfaceRef> reads;
    reads.reserve(items.size() * 2);
    for (const BatchItem &item : items) {
        Texture *inputTexture = texture(item.input);
        Texture *secondaryTexture = item.secondary ? texture(item.secondary) : inputTexture;
        if (!inputTexture || !secondaryTexture) {
            return false;
        }
        const auto &vp = item.viewport;
        if (vp[2] == 0 || vp[3] == 0 || vp[0] + vp[2] > targetWidth || vp[1] + vp[3] > targetHeight) {
            return false;
        }
        const UploadAllocation parameterData = uploads.allocate((item.parameters.size() + 15) & ~size_t{15}, storageOffsetAlignment);
        if (!parameterData) {
            return false;
        }
        std::memset(parameterData.bytes, 0, parameterData.size);
        std::memcpy(parameterData.bytes, item.parameters.data(), item.parameters.size());
        BindGroupKey key;
        key.layout = reinterpret_cast<uintptr_t>(layouts_[index].get());
        key.words[0] = inputTexture->id();
        key.words[1] = secondaryTexture->id();
        key.words[2] = parameterData.bufferId;
        key.words[3] = parameterData.size;
        auto bindGroup = bindGroups_.get(device_, layouts_[index].get(), key, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
            for (uint32_t entry = 0; entry < 4; ++entry) {
                entries[entry] = WGPU_BIND_GROUP_ENTRY_INIT;
                entries[entry].binding = entry;
            }
            entries[0].textureView = inputTexture->view();
            entries[1].textureView = secondaryTexture->view();
            entries[2].sampler = sampler_.get();
            entries[3].binding = 3 + index;
            entries[3].buffer = parameterData.buffer;
            entries[3].offset = 0;
            entries[3].size = parameterData.size;
            return 4;
        });
        if (!bindGroup) {
            return false;
        }
        prepared.push_back({std::move(bindGroup), static_cast<uint32_t>(parameterData.offset), vp});
        reads.push_back(item.input);
        if (item.secondary) {
            reads.push_back(item.secondary);
        }
    }
    const size_t operation = encoder.beginDraw({output, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
    encoder.addDraw(operation, reads, [pass, prepared = std::move(prepared)](WGPURenderPassEncoder passEncoder, const DrawTarget &) {
        wgpuRenderPassEncoderSetPipeline(passEncoder, pass);
        for (const PreparedDraw &draw : prepared) {
            wgpuRenderPassEncoderSetBindGroup(passEncoder, 0, draw.bindGroup->get(), 1, &draw.dynamicOffset);
            wgpuRenderPassEncoderSetViewport(
                passEncoder,
                static_cast<float>(draw.viewport[0]),
                static_cast<float>(draw.viewport[1]),
                static_cast<float>(draw.viewport[2]),
                static_cast<float>(draw.viewport[3]),
                0.0f,
                1.0f
            );
            wgpuRenderPassEncoderSetScissorRect(
                passEncoder,
                draw.viewport[0],
                draw.viewport[1],
                draw.viewport[2],
                draw.viewport[3]
            );
            wgpuRenderPassEncoderDraw(passEncoder, 4, 1, 0, 0);
        }
    });
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::webgpu
