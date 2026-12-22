//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/Filters/VariableBlur.h"
#include "WebGPU/PixelFormat.h"
#include "WebGPU/ShaderSources.h"
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

namespace ipr::webgpu {

using rendering::SurfaceRef;

namespace {

// `Shaders/VariableBlur.wgsl`'s structures in WGSL's storage layout (Metal's uniforms).
struct CopyUniforms {
    InputRegionData input;
    std::array<float, 2> origin{};
    uint32_t width = 0;
    uint32_t height = 0;
};
static_assert(sizeof(CopyUniforms) == 64, "WGSL's storage layout of CopyUniforms");

struct MirrorCopyUniforms {
    InputRegionData input;
    std::array<float, 2> origin{};
    std::array<float, 2> clampMin{};
    std::array<float, 2> clampMax{};
    uint32_t width = 0;
    uint32_t height = 0;
    int32_t skipsBaseLevel = 0;
    std::array<int32_t, 3> padding{};
};
static_assert(sizeof(MirrorCopyUniforms) == 96, "WGSL's storage layout of MirrorCopyUniforms");

struct DownsampleUniforms {
    std::array<float, 2> texel{};
    uint32_t width = 0;
    uint32_t height = 0;
};
static_assert(sizeof(DownsampleUniforms) == 16, "WGSL's storage layout of DownsampleUniforms");

struct DrawUniforms {
    std::array<float, 4> maskAtlasRect{};
    std::array<float, 4> maskSampleRect{};
    std::array<float, 2> maskFrameMin{};
    std::array<float, 2> maskFrameMax{};
    std::array<float, 4> fillMaskAtlasRect{};
    std::array<float, 4> fillMaskSampleRect{};
    std::array<float, 2> fillMaskFrameMin{};
    std::array<float, 2> fillMaskFrameMax{};
    std::array<float, 2> inputFrameMin{};
    std::array<float, 2> inputFrameMax{};
    std::array<float, 2> chainOrigin{};
    std::array<float, 2> chainSize{};
    std::array<float, 2> tap{};
    std::array<float, 2> drawableSize{};
    float maxBlur = 0;
    float fillRadius = 0;
    float darkenOpacity = 0;
    float lightenOpacity = 0;
    float normalOpacity = 0;
    int32_t hasMask = 0;
    int32_t hasFillMask = 0;
    int32_t drawsFill = 0;
    int32_t normalizesEdges = 0;
    int32_t fade = 0;
    std::array<int32_t, 2> padding{};
};
static_assert(sizeof(DrawUniforms) == 192, "WGSL's storage layout of VariableBlurUniforms");

/// The texture a pooled surface stands for, sharing the surface's ownership.
std::shared_ptr<Texture> sharedTexture(const SurfaceRef &surface) {
    return std::shared_ptr<Texture>(surface, texture(surface));
}

UploadAllocation upload(BlurContext &context, const void *bytes, size_t size) {
    const UploadAllocation allocation = context.uploads.allocate((size + 15) & ~size_t{15}, context.capabilities.minStorageBufferOffsetAlignment);
    if (allocation) {
        std::memset(allocation.bytes, 0, allocation.size);
        std::memcpy(allocation.bytes, bytes, size);
    }
    return allocation;
}

WGPUBindGroupEntry textureEntry(uint32_t binding, WGPUTextureView view) {
    WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
    entry.binding = binding;
    entry.textureView = view;
    return entry;
}

WGPUBindGroupEntry samplerEntry(uint32_t binding, WGPUSampler sampler) {
    WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
    entry.binding = binding;
    entry.sampler = sampler;
    return entry;
}

WGPUBindGroupEntry staticBufferEntry(uint32_t binding, const UploadAllocation &allocation) {
    WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
    entry.binding = binding;
    entry.buffer = allocation.buffer;
    entry.offset = 0;
    entry.size = allocation.size;
    return entry;
}

ShaderModuleHandle makeModule(WGPUDevice device, const char *format) {
    std::string code = std::string(kSamplingShader) + kVariableBlurShader;
    const std::string placeholder = "CHAIN_FORMAT";
    for (size_t found = code.find(placeholder); found != std::string::npos; found = code.find(placeholder, found)) {
        code.replace(found, placeholder.size(), format);
    }
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = {code.data(), code.size()};
    WGPUShaderModuleDescriptor descriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    descriptor.nextInChain = &source.chain;
    descriptor.label = stringView("IPR variable blur");
    return ShaderModuleHandle(wgpuDeviceCreateShaderModule(device, &descriptor));
}

} // namespace

VariableBlurPipelines::VariableBlurPipelines(WGPUDevice device) : device_(device) {
    eightBit_ = makeModule(device_, "rgba8unorm");
    float16_ = makeModule(device_, "rgba16float");

    WGPUSamplerDescriptor samplerDescriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
    samplerDescriptor.addressModeU = WGPUAddressMode_ClampToEdge;
    samplerDescriptor.addressModeV = WGPUAddressMode_ClampToEdge;
    samplerDescriptor.minFilter = WGPUFilterMode_Linear;
    samplerDescriptor.magFilter = WGPUFilterMode_Linear;
    linear_ = SamplerHandle(wgpuDeviceCreateSampler(device_, &samplerDescriptor));
    samplerDescriptor.mipmapFilter = WGPUMipmapFilterMode_Linear;
    mipmap_ = SamplerHandle(wgpuDeviceCreateSampler(device_, &samplerDescriptor));

    const auto layoutEntry = [](uint32_t binding, WGPUShaderStage visibility) {
        WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entry.binding = binding;
        entry.visibility = visibility;
        return entry;
    };
    const auto sampled = [&](uint32_t binding, WGPUShaderStage visibility) {
        WGPUBindGroupLayoutEntry entry = layoutEntry(binding, visibility);
        entry.texture.sampleType = WGPUTextureSampleType_Float;
        entry.texture.viewDimension = WGPUTextureViewDimension_2D;
        return entry;
    };
    const auto filtering = [&](uint32_t binding, WGPUShaderStage visibility) {
        WGPUBindGroupLayoutEntry entry = layoutEntry(binding, visibility);
        entry.sampler.type = WGPUSamplerBindingType_Filtering;
        return entry;
    };
    const auto storage = [&](uint32_t binding, WGPUShaderStage visibility) {
        WGPUBindGroupLayoutEntry entry = layoutEntry(binding, visibility);
        entry.buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        entry.buffer.hasDynamicOffset = true;
        return entry;
    };
    const auto makeLayout = [this](const std::vector<WGPUBindGroupLayoutEntry> &entries, BindGroupLayoutHandle &layout, auto &pipelineLayout) {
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
    // Each kernel's layout is made with its pipeline (`kernel`): the storage texture's format is the layout's.
    makeLayout(
        {sampled(6, WGPUShaderStage_Fragment), sampled(7, WGPUShaderStage_Fragment), sampled(8, WGPUShaderStage_Fragment),
            filtering(9, WGPUShaderStage_Fragment), storage(10, WGPUShaderStage_Fragment)},
        drawLayout_,
        drawPipelineLayout_
    );
}

WGPUTextureFormat VariableBlurPipelines::chainFormat(WGPUTextureFormat format) {
    switch (format) {
        case WGPUTextureFormat_BGRA8Unorm:
        case WGPUTextureFormat_RGBA8Unorm:
            return WGPUTextureFormat_RGBA8Unorm;
        case WGPUTextureFormat_RGBA16Float:
            return WGPUTextureFormat_RGBA16Float;
        default:
            return WGPUTextureFormat_Undefined;
    }
}

WGPUShaderModule VariableBlurPipelines::module(WGPUTextureFormat format) {
    return format == WGPUTextureFormat_RGBA16Float ? float16_.get() : eightBit_.get();
}

namespace {

constexpr const char *kKernelEntryPoints[] = {
    "variableBlurCopyKernel",
    "variableBlurMirrorCopyKernel",
    "variableBlurDownsampleKernel",
};

struct KernelLayoutPair {
    BindGroupLayoutHandle layout;
    PipelineLayoutHandle pipelineLayout;
};

std::shared_ptr<KernelLayoutPair> makeKernelLayouts(WGPUDevice device, uint32_t kindIndex, WGPUTextureFormat format) {
    // Binding 0 the level read, 1 the level written, 2 the sampler, then the kernel's uniforms.
    WGPUBindGroupLayoutEntry entries[4];
    for (uint32_t index = 0; index < 4; ++index) {
        entries[index] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entries[index].binding = index;
        entries[index].visibility = WGPUShaderStage_Compute;
    }
    entries[0].texture.sampleType = WGPUTextureSampleType_Float;
    entries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[1].storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
    entries[1].storageTexture.format = format;
    entries[1].storageTexture.viewDimension = WGPUTextureViewDimension_2D;
    entries[2].sampler.type = WGPUSamplerBindingType_Filtering;
    entries[3].binding = 3 + kindIndex;
    entries[3].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    entries[3].buffer.hasDynamicOffset = true;
    auto pair = std::make_shared<KernelLayoutPair>();
    WGPUBindGroupLayoutDescriptor layoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    layoutDescriptor.entryCount = 4;
    layoutDescriptor.entries = entries;
    pair->layout = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device, &layoutDescriptor));
    WGPUBindGroupLayout layouts[] = {pair->layout.get()};
    WGPUPipelineLayoutDescriptor pipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pipelineLayoutDescriptor.bindGroupLayoutCount = 1;
    pipelineLayoutDescriptor.bindGroupLayouts = layouts;
    pair->pipelineLayout = PipelineLayoutHandle(wgpuDeviceCreatePipelineLayout(device, &pipelineLayoutDescriptor));
    return pair;
}

template <typename Action>
bool withDrawDescriptor(
    WGPUShaderModule shader,
    WGPUPipelineLayout layout,
    WGPUTextureFormat format,
    Action &&action
) {
    if (!shader || !layout || format == WGPUTextureFormat_Undefined) {
        return false;
    }
    // Every pixel of the output is written, without blending (Metal's full-screen pipeline).
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = shader;
    fragment.entryPoint = stringView("variableBlurFragment");
    fragment.targetCount = 1;
    fragment.targets = &target;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView("variableBlurFragment");
    descriptor.layout = layout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView("variableBlurVertex");
    descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragment;
    action(descriptor);
    return true;
}

} // namespace

const VariableBlurPipelines::KernelPipeline *VariableBlurPipelines::kernel(Kernel kind, WGPUTextureFormat format) {
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(kind);
    const auto found = kernels_.find(key);
    if (found != kernels_.end()) {
        return &found->second;
    }
    WGPUShaderModule shader = module(format);
    if (!shader || chainFormat(format) != format) {
        return nullptr;
    }
    const uint32_t kindIndex = static_cast<uint32_t>(kind);
    auto layouts = makeKernelLayouts(device_, kindIndex, format);
    if (!layouts->layout || !layouts->pipelineLayout) {
        return nullptr;
    }
    WGPUComputePipelineDescriptor descriptor = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView(kKernelEntryPoints[kindIndex]);
    descriptor.layout = layouts->pipelineLayout.get();
    descriptor.compute.module = shader;
    descriptor.compute.entryPoint = stringView(kKernelEntryPoints[kindIndex]);
    KernelPipeline result;
    result.layout = std::move(layouts->layout);
    result.pipelineLayout = std::move(layouts->pipelineLayout);
    result.pipeline = decltype(result.pipeline)(wgpuDeviceCreateComputePipeline(device_, &descriptor));
    if (!result.pipeline) {
        return nullptr;
    }
    return &kernels_.emplace(key, std::move(result)).first->second;
}

WGPURenderPipeline VariableBlurPipelines::drawPipeline(WGPUTextureFormat format) {
    const uint64_t key = static_cast<uint64_t>(format);
    const auto found = draws_.find(key);
    if (found != draws_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withDrawDescriptor(
        eightBit_.get(),
        drawPipelineLayout_.get(),
        format,
        [&](const WGPURenderPipelineDescriptor &descriptor) {
            created = wgpuDeviceCreateRenderPipeline(device_, &descriptor);
        }
    );
    if (!created) {
        return nullptr;
    }
    draws_.emplace(key, RenderPipelineHandle(created));
    return created;
}

void VariableBlurPipelines::prepareAsync(WGPUTextureFormat destinationFormat, PipelinePreparation &preparation) {
    if (destinationFormat == WGPUTextureFormat_Undefined) {
        return;
    }
    const uint64_t drawKey = static_cast<uint64_t>(destinationFormat);
    if (!draws_.contains(drawKey)) {
        if (!withDrawDescriptor(
                eightBit_.get(),
                drawPipelineLayout_.get(),
                destinationFormat,
                [&](const WGPURenderPipelineDescriptor &descriptor) {
                    preparation.createRenderPipeline(descriptor, [this, drawKey](RenderPipelineHandle handle) {
                        draws_.try_emplace(drawKey, std::move(handle));
                    });
                }
            )) {
            preparation.noteFailure();
        }
    }
    const WGPUTextureFormat format = chainFormat(destinationFormat);
    if (format == WGPUTextureFormat_Undefined) {
        return;
    }
    WGPUShaderModule shader = module(format);
    if (!shader) {
        preparation.noteFailure();
        return;
    }
    for (const Kernel kind : {Kernel::copy, Kernel::mirrorCopy, Kernel::downsample}) {
        const uint32_t kindIndex = static_cast<uint32_t>(kind);
        const uint64_t key = (static_cast<uint64_t>(format) << 8) | kindIndex;
        if (kernels_.contains(key)) {
            continue;
        }
        auto layouts = makeKernelLayouts(device_, kindIndex, format);
        if (!layouts->layout || !layouts->pipelineLayout) {
            preparation.noteFailure();
            continue;
        }
        WGPUComputePipelineDescriptor descriptor = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        descriptor.label = stringView(kKernelEntryPoints[kindIndex]);
        descriptor.layout = layouts->pipelineLayout.get();
        descriptor.compute.module = shader;
        descriptor.compute.entryPoint = stringView(kKernelEntryPoints[kindIndex]);
        preparation.createComputePipeline(descriptor, [this, key, layouts](ComputePipelineHandle handle) {
            if (!kernels_.contains(key)) {
                KernelPipeline entry;
                entry.pipeline = std::move(handle);
                entry.layout = std::move(layouts->layout);
                entry.pipelineLayout = std::move(layouts->pipelineLayout);
                kernels_.emplace(key, std::move(entry));
            }
        });
    }
}

std::optional<rendering::BackdropChain> VariableBlurPipelines::buildChain(
    BlurContext &context,
    const VariableBlurChainSource &source,
    const rendering::VariableBlurChain &layout,
    WGPUTextureFormat destinationFormat,
    std::string &failure
) {
    Texture *input = texture(source.input);
    const WGPUTextureFormat format = chainFormat(destinationFormat);
    const Kernel first = source.mirrored ? Kernel::mirrorCopy : Kernel::copy;
    const KernelPipeline *copyKernel = kernel(first, format);
    const KernelPipeline *downsampleKernel = kernel(Kernel::downsample, format);
    if (!input || !copyKernel || !downsampleKernel) {
        failure = "variable blur pipelines are unavailable";
        return std::nullopt;
    }
    const uint32_t width = layout.width();
    const uint32_t height = layout.height();
    const int count = layout.count();
    if (width == 0 || height == 0 || count < 1) {
        failure = "the chain holds no texel";
        return std::nullopt;
    }
    const SurfaceRef chain = context.acquireMipmapped(width, height, format, TextureUsage::ShaderRead | TextureUsage::ShaderWrite);
    Texture *chainTexture = texture(chain);
    if (!chainTexture || static_cast<int>(chainTexture->mipLevelCount()) < count) {
        if (chain) {
            context.release(chain);
        }
        failure = "the chain's texture could not be allocated";
        return std::nullopt;
    }
    const std::array<float, 2> origin = {static_cast<float>(-layout.originX), static_cast<float>(-layout.originY)};
    // The first level.
    UploadAllocation copyData;
    if (source.mirrored) {
        MirrorCopyUniforms uniforms;
        uniforms.input = source.region;
        uniforms.origin = origin;
        uniforms.clampMin = source.clampMin;
        uniforms.clampMax = source.clampMax;
        uniforms.width = width;
        uniforms.height = height;
        uniforms.skipsBaseLevel = layout.skipsBaseLevel ? 1 : 0;
        copyData = upload(context, &uniforms, sizeof(uniforms));
    } else {
        CopyUniforms uniforms;
        uniforms.input = source.region;
        uniforms.origin = origin;
        uniforms.width = width;
        uniforms.height = height;
        copyData = upload(context, &uniforms, sizeof(uniforms));
    }
    if (!copyData) {
        context.release(chain);
        failure = "upload memory is exhausted";
        return std::nullopt;
    }
    const uint32_t uniformBinding = 3 + static_cast<uint32_t>(first);
    WGPUComputePipeline copyPipeline = copyKernel->pipeline.get();
    WGPUComputePipeline downsamplePipeline = downsampleKernel->pipeline.get();
    BindGroupKey copyKey;
    copyKey.layout = reinterpret_cast<uintptr_t>(copyKernel->layout.get());
    copyKey.words[0] = input->id();
    copyKey.words[1] = chainTexture->id();
    copyKey.words[2] = 0;
    copyKey.words[3] = copyData.bufferId;
    copyKey.words[4] = copyData.size;
    auto copyGroup = bindGroups_.get(device_, copyKernel->layout.get(), copyKey, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
        entries[0] = textureEntry(0, input->view());
        entries[1] = textureEntry(1, chainTexture->levelView(0));
        entries[2] = samplerEntry(2, linear_.get());
        entries[3] = staticBufferEntry(uniformBinding, copyData);
        return 4;
    });
    if (!copyGroup) {
        context.release(chain);
        failure = "a variable blur bind group could not be created";
        return std::nullopt;
    }
    const uint32_t copyOffset = static_cast<uint32_t>(copyData.offset);
    const uint32_t groupsX = (width + 15) / 16;
    const uint32_t groupsY = (height + 15) / 16;
    context.encoder.addComputeDispatch({source.input}, {chain}, [copyPipeline, copyGroup, copyOffset, groupsX, groupsY](WGPUComputePassEncoder pass) {
        wgpuComputePassEncoderSetPipeline(pass, copyPipeline);
        wgpuComputePassEncoderSetBindGroup(pass, 0, copyGroup->get(), 1, &copyOffset);
        wgpuComputePassEncoderDispatchWorkgroups(pass, groupsX, groupsY, 1);
    });
    // Each further level from the one above, sampled linearly at level 0 of its own view.
    for (int level = 1; level < count; ++level) {
        DownsampleUniforms uniforms;
        uniforms.width = width >> level;
        uniforms.height = height >> level;
        if (uniforms.width == 0 || uniforms.height == 0) {
            break;
        }
        uniforms.texel = {1.0f / static_cast<float>(uniforms.width), 1.0f / static_cast<float>(uniforms.height)};
        const UploadAllocation data = upload(context, &uniforms, sizeof(uniforms));
        if (!data) {
            context.release(chain);
            failure = "upload memory is exhausted";
            return std::nullopt;
        }
        BindGroupKey downsampleKey;
        downsampleKey.layout = reinterpret_cast<uintptr_t>(downsampleKernel->layout.get());
        downsampleKey.words[0] = chainTexture->id();
        downsampleKey.words[1] = static_cast<uint64_t>(level - 1);
        downsampleKey.words[2] = static_cast<uint64_t>(level);
        downsampleKey.words[3] = data.bufferId;
        downsampleKey.words[4] = data.size;
        auto group = bindGroups_.get(device_, downsampleKernel->layout.get(), downsampleKey, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
            entries[0] = textureEntry(0, chainTexture->levelView(static_cast<uint32_t>(level - 1)));
            entries[1] = textureEntry(1, chainTexture->levelView(static_cast<uint32_t>(level)));
            entries[2] = samplerEntry(2, linear_.get());
            entries[3] = staticBufferEntry(5, data);
            return 4;
        });
        if (!group) {
            context.release(chain);
            failure = "a variable blur bind group could not be created";
            return std::nullopt;
        }
        const uint32_t downsampleOffset = static_cast<uint32_t>(data.offset);
        const uint32_t x = (uniforms.width + 15) / 16;
        const uint32_t y = (uniforms.height + 15) / 16;
        context.encoder.addComputeDispatch({}, {chain}, [downsamplePipeline, group, downsampleOffset, x, y](WGPUComputePassEncoder pass) {
            wgpuComputePassEncoderSetPipeline(pass, downsamplePipeline);
            wgpuComputePassEncoderSetBindGroup(pass, 0, group->get(), 1, &downsampleOffset);
            wgpuComputePassEncoderDispatchWorkgroups(pass, x, y, 1);
        });
    }
    rendering::BackdropChain result;
    result.texture = chain;
    result.sampled = context.surface(Texture::leadingLevels(sharedTexture(chain), static_cast<uint32_t>(count)));
    result.origin = origin;
    result.size = {static_cast<float>(width), static_cast<float>(height)};
    result.scale = layout.skipsBaseLevel ? 0.5f : 1.0f;
    if (!result.sampled) {
        context.release(chain);
        failure = "the chain's levels could not be viewed";
        return std::nullopt;
    }
    return result;
}

SurfaceRef VariableBlurPipelines::draw(
    BlurContext &context,
    const rendering::VariableBlurDraw &draw,
    size_t width,
    size_t height,
    double renderScale,
    std::string &failure
) {
    const WGPUTextureFormat format = textureFormat(draw.format, context.capabilities);
    if (format == WGPUTextureFormat_Undefined || width == 0 || height == 0) {
        failure = "the variable blur's format or size is invalid";
        return nullptr;
    }
    if (draw.transparent) {
        // `VariableBlurFilter::render` returns before drawing: a transparent surface of the drawable's size.
        const SurfaceRef output = context.acquire(width, height, format, TextureUsage::RenderTarget | TextureUsage::ShaderRead);
        if (output) {
            context.encoder.endDraw(context.encoder.beginDraw({output, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 0, 0, 0}}));
        }
        return output;
    }
    if (!draw.input || !draw.input->surface) {
        failure = "the variable blur has no input";
        return nullptr;
    }
    WGPURenderPipeline pipeline = drawPipeline(format);
    if (!pipeline) {
        failure = "variable blur pipelines are unavailable";
        return nullptr;
    }
    VariableBlurChainSource source;
    source.input = draw.input->surface;
    inputRegion(*draw.input, renderScale, source.region);
    const auto chain = buildChain(context, source, draw.chain, format, failure);
    if (!chain) {
        return nullptr;
    }
    DrawUniforms uniforms;
    uniforms.inputFrameMin = source.region.frameMin;
    uniforms.inputFrameMax = source.region.frameMax;
    uniforms.chainOrigin = chain->origin;
    uniforms.chainSize = chain->size;
    uniforms.tap = {0.25f / chain->size[0], 0.25f / chain->size[1]};
    uniforms.drawableSize = {static_cast<float>(width), static_cast<float>(height)};
    uniforms.maxBlur = draw.maxBlur;
    uniforms.fillRadius = draw.fillRadius;
    uniforms.darkenOpacity = draw.darkenOpacity;
    uniforms.lightenOpacity = draw.lightenOpacity;
    uniforms.normalOpacity = draw.normalOpacity;
    uniforms.drawsFill = draw.drawsFill ? 1 : 0;
    uniforms.normalizesEdges = draw.normalizesEdges ? 1 : 0;
    uniforms.fade = draw.fade ? 1 : 0;
    // An unused coverage binds the input in its place.
    SurfaceRef maskSurface = draw.input->surface;
    SurfaceRef fillMaskSurface = draw.input->surface;
    if (draw.hasMask) {
        uniforms.hasMask = 1;
        // A bound mask that produced nothing this frame covers nothing: its frame stays empty.
        InputRegionData region;
        if (draw.mask && draw.mask->surface) {
            inputRegion(*draw.mask, renderScale, region);
            uniforms.maskAtlasRect = region.atlasRect;
            uniforms.maskSampleRect = region.sampleRect;
            uniforms.maskFrameMin = region.frameMin;
            uniforms.maskFrameMax = region.frameMax;
            maskSurface = draw.mask->surface;
        }
    }
    if (draw.hasFillMask) {
        uniforms.hasFillMask = 1;
        InputRegionData region;
        if (draw.fillMask && draw.fillMask->surface) {
            inputRegion(*draw.fillMask, renderScale, region);
            uniforms.fillMaskAtlasRect = region.atlasRect;
            uniforms.fillMaskSampleRect = region.sampleRect;
            uniforms.fillMaskFrameMin = region.frameMin;
            uniforms.fillMaskFrameMax = region.frameMax;
            fillMaskSurface = draw.fillMask->surface;
        }
    }
    const UploadAllocation uniformData = upload(context, &uniforms, sizeof(uniforms));
    const SurfaceRef output = uniformData ? context.acquire(width, height, format, TextureUsage::RenderTarget | TextureUsage::ShaderRead) : nullptr;
    if (!output) {
        context.release(chain->texture);
        failure = uniformData ? "the output could not be allocated" : "upload memory is exhausted";
        return nullptr;
    }
    Texture *sampledTexture = texture(chain->sampled);
    Texture *maskTexture = texture(maskSurface);
    Texture *fillMaskTexture = texture(fillMaskSurface);
    BindGroupKey drawKey;
    drawKey.layout = reinterpret_cast<uintptr_t>(drawLayout_.get());
    drawKey.words[0] = sampledTexture->id();
    drawKey.words[1] = maskTexture->id();
    drawKey.words[2] = fillMaskTexture->id();
    drawKey.words[3] = uniformData.bufferId;
    drawKey.words[4] = uniformData.size;
    auto group = bindGroups_.get(device_, drawLayout_.get(), drawKey, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
        entries[0] = textureEntry(6, sampledTexture->view());
        entries[1] = textureEntry(7, maskTexture->view());
        entries[2] = textureEntry(8, fillMaskTexture->view());
        entries[3] = samplerEntry(9, mipmap_.get());
        entries[4] = staticBufferEntry(10, uniformData);
        return 5;
    });
    if (!group) {
        context.release(output);
        context.release(chain->texture);
        failure = "a variable blur bind group could not be created";
        return nullptr;
    }
    const uint32_t drawOffset = static_cast<uint32_t>(uniformData.offset);
    const size_t operation = context.encoder.beginDraw({output, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 0, 0, 0}});
    const SurfaceRef sampled = chain->sampled;
    context.encoder.addDraw(operation, {sampled, maskSurface, fillMaskSurface}, [pipeline, group, drawOffset](WGPURenderPassEncoder pass, const DrawTarget &) {
        wgpuRenderPassEncoderSetPipeline(pass, pipeline);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, group->get(), 1, &drawOffset);
        wgpuRenderPassEncoderDraw(pass, 4, 1, 0, 0);
    });
    context.encoder.endDraw(operation);
    context.release(chain->texture);
    return output;
}

} // namespace ipr::webgpu
