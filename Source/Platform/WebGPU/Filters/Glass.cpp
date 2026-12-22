//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/Filters/Glass.h"
#include "WebGPU/Filters/GlassUniforms.h"
#include "WebGPU/ShaderSources.h"
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <type_traits>
#include <vector>

namespace ipr::webgpu {

using rendering::SurfaceRef;

namespace {

UploadAllocation upload(BlurContext &context, const void *bytes, size_t size) {
    const UploadAllocation allocation = context.uploads.allocate((size + 15) & ~size_t{15}, context.capabilities.minStorageBufferOffsetAlignment);
    if (allocation) {
        std::memset(allocation.bytes, 0, allocation.size);
        std::memcpy(allocation.bytes, bytes, size);
    }
    return allocation;
}

constexpr const char *kFragments[] = {
    "glassBackgroundFragment",
    "glassBackgroundSDFFragment",
    "glassForegroundFragment",
    "glassForegroundSDFFragment",
};

template <typename Action>
bool withPipelineDescriptor(
    WGPUShaderModule shader,
    WGPUPipelineLayout backgroundLayout,
    WGPUPipelineLayout foregroundLayout,
    uint32_t kindIndex,
    WGPUTextureFormat format,
    Action &&action
) {
    const bool background = kindIndex == 0 || kindIndex == 1;
    WGPUPipelineLayout layout = background ? backgroundLayout : foregroundLayout;
    if (!shader || !layout || format == WGPUTextureFormat_Undefined) {
        return false;
    }
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = shader;
    fragment.entryPoint = stringView(kFragments[kindIndex]);
    fragment.constantCount = 0;
    fragment.constants = nullptr;
    fragment.targetCount = 1;
    fragment.targets = &target;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView(kFragments[kindIndex]);
    descriptor.layout = layout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView("glassVertex");
    descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragment;
    action(descriptor);
    return true;
}

} // namespace

GlassPipelines::GlassPipelines(WGPUDevice device) : device_(device) {
    const std::string code = std::string("diagnostic(off, derivative_uniformity);\n") + kSamplingShader + kSDFElementShader + kGlassShader;
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = {code.data(), code.size()};
    WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shaderDescriptor.nextInChain = &source.chain;
    shaderDescriptor.label = stringView("IPR glass");
    shader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shaderDescriptor));

    // Trilinear clamped sampler for the source; bilinear clamped sampler for the shape surface.
    WGPUSamplerDescriptor samplerDescriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
    samplerDescriptor.addressModeU = WGPUAddressMode_ClampToEdge;
    samplerDescriptor.addressModeV = WGPUAddressMode_ClampToEdge;
    samplerDescriptor.minFilter = WGPUFilterMode_Linear;
    samplerDescriptor.magFilter = WGPUFilterMode_Linear;
    samplerDescriptor.mipmapFilter = WGPUMipmapFilterMode_Linear;
    mipmapLinear_ = SamplerHandle(wgpuDeviceCreateSampler(device_, &samplerDescriptor));
    samplerDescriptor.mipmapFilter = WGPUMipmapFilterMode_Nearest;
    mipmapNearest_ = SamplerHandle(wgpuDeviceCreateSampler(device_, &samplerDescriptor));

    // Background binds params and draw (4, 5); foreground binds draw and foreground params (5, 6).
    const auto makeLayout = [this](std::initializer_list<uint32_t> buffers, BindGroupLayoutHandle &layout, auto &pipelineLayout) {
        std::vector<WGPUBindGroupLayoutEntry> entries;
        for (uint32_t binding = 0; binding < 4; ++binding) {
            WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
            entry.binding = binding;
            entry.visibility = WGPUShaderStage_Fragment;
            if (binding < 2) {
                entry.texture.sampleType = WGPUTextureSampleType_Float;
                entry.texture.viewDimension = WGPUTextureViewDimension_2D;
            } else {
                entry.sampler.type = WGPUSamplerBindingType_Filtering;
            }
            entries.push_back(entry);
        }
        for (const uint32_t binding : buffers) {
            WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
            entry.binding = binding;
            entry.visibility = WGPUShaderStage_Fragment;
            entry.buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
            entry.buffer.hasDynamicOffset = true;
            entries.push_back(entry);
        }
        WGPUBindGroupLayoutDescriptor descriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        descriptor.entryCount = entries.size();
        descriptor.entries = entries.data();
        layout = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &descriptor));
        WGPUBindGroupLayout layouts[] = {layout.get()};
        WGPUPipelineLayoutDescriptor pipelineDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pipelineDescriptor.bindGroupLayoutCount = 1;
        pipelineDescriptor.bindGroupLayouts = layouts;
        pipelineLayout = std::remove_reference_t<decltype(pipelineLayout)>(wgpuDeviceCreatePipelineLayout(device_, &pipelineDescriptor));
    };
    makeLayout({4, 5}, backgroundLayout_, backgroundPipelineLayout_);
    makeLayout({5, 6}, foregroundLayout_, foregroundPipelineLayout_);
}

WGPURenderPipeline GlassPipelines::pipeline(Kind kind, WGPUTextureFormat format) {
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(kind);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withPipelineDescriptor(
        shader_.get(),
        backgroundPipelineLayout_.get(),
        foregroundPipelineLayout_.get(),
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

void GlassPipelines::prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation) {
    if (format == WGPUTextureFormat_Undefined) {
        return;
    }
    const auto enqueue = [&](Kind kind) {
        const uint64_t key = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(kind);
        if (pipelines_.contains(key)) {
            return;
        }
        if (!withPipelineDescriptor(
                shader_.get(),
                backgroundPipelineLayout_.get(),
                foregroundPipelineLayout_.get(),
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
    };
    enqueue(Kind::background);
    enqueue(Kind::backgroundSDF);
    enqueue(Kind::foreground);
    enqueue(Kind::foregroundSDF);
}

SurfaceRef GlassPipelines::record(
    BlurContext &context,
    WGPURenderPipeline pipeline,
    WGPUBindGroupLayout layout,
    const SurfaceRef &source,
    const SurfaceRef &shape,
    const std::vector<std::pair<uint32_t, UploadAllocation>> &buffers,
    size_t width,
    size_t height,
    WGPUTextureFormat format
) {
    Texture *sourceTexture = texture(source);
    Texture *shapeTexture = shape ? texture(shape) : sourceTexture;
    if (!sourceTexture || !shapeTexture) {
        return nullptr;
    }
    const SurfaceRef output = context.acquire(width, height, format, TextureUsage::RenderTarget | TextureUsage::ShaderRead);
    if (!output || buffers.size() > 3) {
        if (output) {
            context.release(output);
        }
        return nullptr;
    }
    BindGroupKey key;
    key.layout = reinterpret_cast<uintptr_t>(layout);
    key.words[0] = sourceTexture->id();
    key.words[1] = shapeTexture->id();
    std::array<uint32_t, 3> dynamicOffsets{};
    const uint32_t offsetCount = static_cast<uint32_t>(buffers.size());
    for (size_t index = 0; index < buffers.size(); ++index) {
        key.words[2 + 2 * index] = buffers[index].second.bufferId;
        key.words[3 + 2 * index] = buffers[index].second.size;
        dynamicOffsets[index] = static_cast<uint32_t>(buffers[index].second.offset);
    }
    auto bindGroup = bindGroups_.get(device_, layout, key, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
        for (uint32_t binding = 0; binding < 4; ++binding) {
            entries[binding] = WGPU_BIND_GROUP_ENTRY_INIT;
            entries[binding].binding = binding;
        }
        entries[0].textureView = sourceTexture->view();
        entries[1].textureView = shapeTexture->view();
        entries[2].sampler = mipmapLinear_.get();
        entries[3].sampler = mipmapNearest_.get();
        size_t count = 4;
        for (const auto &[binding, allocation] : buffers) {
            entries[count] = WGPU_BIND_GROUP_ENTRY_INIT;
            entries[count].binding = binding;
            entries[count].buffer = allocation.buffer;
            entries[count].offset = 0;
            entries[count].size = allocation.size;
            ++count;
        }
        return count;
    });
    if (!bindGroup) {
        context.release(output);
        return nullptr;
    }
    const size_t operation = context.encoder.beginDraw({output, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 0, 0, 0}});
    context.encoder.addDraw(
        operation,
        {source, shape},
        [pipeline, bindGroup, dynamicOffsets, offsetCount](WGPURenderPassEncoder pass, const DrawTarget &) {
            wgpuRenderPassEncoderSetPipeline(pass, pipeline);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, bindGroup->get(), offsetCount, dynamicOffsets.data());
            wgpuRenderPassEncoderDraw(pass, 4, 1, 0, 0);
        }
    );
    context.encoder.endDraw(operation);
    return output;
}

SurfaceRef GlassPipelines::drawBackground(
    BlurContext &context,
    VariableBlurPipelines &chains,
    const rendering::GlassBackgroundFilterDraw &draw,
    size_t width,
    size_t height,
    WGPUTextureFormat format,
    std::string &failure
) {
    if (!draw.input || !draw.input->surface || width == 0 || height == 0) {
        failure = "the glass background has no input";
        return nullptr;
    }
    WGPURenderPipeline pass = pipeline(draw.sdf ? Kind::backgroundSDF : Kind::background, format);
    if (!pass) {
        failure = "the glass background's pipeline is missing";
        return nullptr;
    }
    SurfaceRef shape;
    if (!draw.sdf) {
        shape = draw.shape ? draw.shape->surface : nullptr;
        if (!shape) {
            failure = "the glass background's shape surface is missing";
            return nullptr;
        }
    }
    std::optional<rendering::BackdropChain> ownChain;
    SurfaceRef source = draw.input->surface;
    if (draw.chain) {
        VariableBlurChainSource chainSource;
        chainSource.input = draw.input->surface;
        inputRegion(*draw.input, draw.chainRenderScale, chainSource.region);
        chainSource.mirrored = true;
        chainSource.clampMin = {std::round(chainSource.region.frameMin[0]), std::round(chainSource.region.frameMin[1])};
        chainSource.clampMax = {std::round(chainSource.region.frameMax[0]) - 1, std::round(chainSource.region.frameMax[1]) - 1};
        ownChain = chains.buildChain(context, chainSource, *draw.chain, format, failure);
        if (!ownChain) {
            failure = "the blur chain could not be built: " + failure;
            return nullptr;
        }
        source = ownChain->sampled;
    } else if (draw.groupChain) {
        source = draw.groupChain->sampled;
    }
    const GlassDrawData drawData = glassDrawData(draw.geometry);
    const GlassBackgroundData &paramsData = draw.glass.params;
    const UploadAllocation params = upload(context, &paramsData, sizeof(paramsData));
    const UploadAllocation geometry = upload(context, &drawData, sizeof(drawData));
    SurfaceRef output;
    if (params && geometry) {
        output = record(context, pass, backgroundLayout_.get(), source, shape, {{4, params}, {5, geometry}}, width, height, format);
    }
    if (ownChain) {
        context.release(ownChain->texture);
    }
    if (!output) {
        failure = "the glass background could not be recorded";
    }
    return output;
}

SurfaceRef GlassPipelines::drawForeground(
    BlurContext &context,
    const rendering::GlassForegroundFilterDraw &draw,
    size_t width,
    size_t height,
    WGPUTextureFormat format,
    std::string &failure
) {
    if (!draw.input || !draw.input->surface || width == 0 || height == 0) {
        failure = "the glass foreground has no input";
        return nullptr;
    }
    WGPURenderPipeline pass = pipeline(draw.sdf ? Kind::foregroundSDF : Kind::foreground, format);
    if (!pass) {
        failure = "the glass foreground's pipeline is missing";
        return nullptr;
    }
    SurfaceRef shape;
    if (!draw.sdf) {
        shape = draw.shape ? draw.shape->surface : nullptr;
        if (!shape) {
            failure = "the glass foreground's shape surface is missing";
            return nullptr;
        }
    }
    const GlassDrawData drawData = glassDrawData(draw.geometry);
    const UploadAllocation geometry = upload(context, &drawData, sizeof(drawData));
    const GlassForegroundData &paramsData = draw.params;
    const UploadAllocation params = upload(context, &paramsData, sizeof(paramsData));
    SurfaceRef output;
    if (geometry && params) {
        output = record(context, pass, foregroundLayout_.get(), draw.input->surface, shape, {{5, geometry}, {6, params}}, width, height, format);
    }
    if (!output) {
        failure = "the glass foreground could not be recorded";
    }
    return output;
}

} // namespace ipr::webgpu
