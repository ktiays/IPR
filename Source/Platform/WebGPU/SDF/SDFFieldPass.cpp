//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/SDF/SDFFieldPass.h"
#include "WebGPU/PixelFormat.h"
#include "WebGPU/SDF/SDFUniforms.h"
#include "WebGPU/ShaderSources.h"
#include "WebGPU/Texture.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <type_traits>
#include <variant>

namespace ipr::webgpu {

using rendering::SurfaceRef;

namespace {

constexpr const char *kEffectFragments[] = {
    "sdfGlassDisplacementFragment",
    "sdfKeyFillHighlightFragment",
    "sdfDiffuseKeyFillHighlightFragment",
    "sdfVisualizationFragment",
};

constexpr const char *kElementFragments[] = {
    "sdfElementWriteFragment",
    "sdfElementUnionTextureFragment",
    "sdfElementSubtractionTextureFragment",
};

template <typename Action>
bool withElementDescriptor(
    WGPUShaderModule shader,
    WGPUPipelineLayout writeLayout,
    WGPUPipelineLayout readLayout,
    uint32_t kindIndex,
    Action &&action
) {
    WGPUPipelineLayout layout = kindIndex == 0 ? writeLayout : readLayout;
    if (!shader || !layout) {
        return false;
    }
    // The field's format, without blending: the union and the subtraction combine in their fragment.
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = WGPUTextureFormat_RGBA16Float;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = shader;
    fragment.entryPoint = stringView(kElementFragments[kindIndex]);
    fragment.targetCount = 1;
    fragment.targets = &target;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView(kElementFragments[kindIndex]);
    descriptor.layout = layout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView("sdfElementVertex");
    descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragment;
    action(descriptor);
    return true;
}

template <typename Action>
bool withEffectDescriptor(
    WGPUDevice device,
    WGPUShaderModule shader,
    WGPUPipelineLayout layout,
    uint32_t kind,
    WGPUTextureFormat format,
    bool blends,
    Action &&action
) {
    if (!shader || !layout || kind >= 4 || format == WGPUTextureFormat_Undefined ||
        (blends && !supportsBlending(device, format))) {
        return false;
    }
    // Premultiplied source-over for the key-fill highlight's second draw over its first.
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    blend.color = {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha};
    blend.alpha = {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha};
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.blend = blends ? &blend : nullptr;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = shader;
    fragment.entryPoint = stringView(kEffectFragments[kind]);
    fragment.targetCount = 1;
    fragment.targets = &target;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView(kEffectFragments[kind]);
    descriptor.layout = layout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView("sdfEffectVertex");
    descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragment;
    action(descriptor);
    return true;
}

template <typename Data>
std::vector<uint8_t> bytesOf(const Data &data) {
    const auto *begin = reinterpret_cast<const uint8_t *>(&data);
    return std::vector<uint8_t>(begin, begin + sizeof(data));
}

UploadAllocation upload(BlurContext &context, const void *bytes, size_t size) {
    const UploadAllocation allocation = context.uploads.allocate((size + 15) & ~size_t{15}, context.capabilities.minStorageBufferOffsetAlignment);
    if (allocation) {
        std::memset(allocation.bytes, 0, allocation.size);
        std::memcpy(allocation.bytes, bytes, size);
    }
    return allocation;
}

UploadAllocation uploadBucketed(BlurContext &context, const void *bytes, size_t actualSize, size_t bucketedSize) {
    const UploadAllocation allocation =
        context.uploads.allocate((bucketedSize + 15) & ~size_t{15}, context.capabilities.minStorageBufferOffsetAlignment);
    if (allocation) {
        std::memset(allocation.bytes, 0, allocation.size);
        std::memcpy(allocation.bytes, bytes, actualSize);
    }
    return allocation;
}

WGPUBindGroupEntry staticBufferEntry(uint32_t binding, const UploadAllocation &allocation) {
    WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
    entry.binding = binding;
    entry.buffer = allocation.buffer;
    entry.offset = 0;
    entry.size = allocation.size;
    return entry;
}

} // namespace

std::vector<SDFEffectOperationData> sdfEffectOperations(const rendering::SDFEffectDraws &draws) {
    std::vector<SDFEffectOperationData> operations;
    operations.reserve(draws.operations.size());
    for (const auto &operation : draws.operations) {
        operations.push_back(std::visit(
            [&](const auto &values) -> SDFEffectOperationData {
                using Values = std::decay_t<decltype(values)>;
                if constexpr (std::is_same_v<Values, rendering::SDFGlassDisplacementDraw>) {
                    return {0, bytesOf(sdfGlassDisplacementData(draws.field, values))};
                } else if constexpr (std::is_same_v<Values, rendering::SDFKeyFillHighlightDraw>) {
                    return {1, bytesOf(sdfKeyFillHighlightData(draws.field, values))};
                } else if constexpr (std::is_same_v<Values, rendering::SDFDiffuseKeyFillHighlightDraw>) {
                    return {2, bytesOf(sdfDiffuseKeyFillHighlightData(draws.field, values))};
                } else {
                    return {3, bytesOf(sdfVisualizationData(draws.field, values))};
                }
            },
            operation
        ));
    }
    return operations;
}

SDFFieldPipelines::SDFFieldPipelines(WGPUDevice device) : device_(device) {
    // The effects take screen derivatives of the field's distance after their per-pixel discards, as Metal's.
    const std::string code = std::string("diagnostic(off, derivative_uniformity);\n") + kSDFElementShader + kSDFEffectShader + kSDFFieldShader;
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = {code.data(), code.size()};
    WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shaderDescriptor.nextInChain = &source.chain;
    shaderDescriptor.label = stringView("IPR SDF");
    shader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shaderDescriptor));

    // The field is read nearest at its own pixels.
    WGPUSamplerDescriptor samplerDescriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
    samplerDescriptor.addressModeU = WGPUAddressMode_ClampToEdge;
    samplerDescriptor.addressModeV = WGPUAddressMode_ClampToEdge;
    nearest_ = SamplerHandle(wgpuDeviceCreateSampler(device_, &samplerDescriptor));

    const auto storage = [](uint32_t binding, WGPUShaderStage visibility) {
        WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entry.binding = binding;
        entry.visibility = visibility;
        entry.buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        entry.buffer.hasDynamicOffset = true;
        return entry;
    };
    const auto sampled = [](uint32_t binding) {
        WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entry.binding = binding;
        entry.visibility = WGPUShaderStage_Fragment;
        entry.texture.sampleType = WGPUTextureSampleType_Float;
        entry.texture.viewDimension = WGPUTextureViewDimension_2D;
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
    const WGPUShaderStage both = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    makeLayout({storage(0, WGPUShaderStage_Vertex), storage(1, both)}, writeLayout_, writePipelineLayout_);
    makeLayout({storage(0, WGPUShaderStage_Vertex), storage(1, both), sampled(2)}, readLayout_, readPipelineLayout_);
    for (uint32_t kind = 0; kind < 4; ++kind) {
        WGPUBindGroupLayoutEntry sampler = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        sampler.binding = 4;
        sampler.visibility = WGPUShaderStage_Fragment;
        sampler.sampler.type = WGPUSamplerBindingType_Filtering;
        makeLayout({sampled(3), sampler, storage(5 + kind, WGPUShaderStage_Fragment)}, effectLayouts_[kind], effectPipelineLayouts_[kind]);
    }
}

WGPURenderPipeline SDFFieldPipelines::elementPipeline(ElementFragment kind) {
    const uint64_t key = (uint64_t{1} << 40) | static_cast<uint64_t>(kind);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withElementDescriptor(
        shader_.get(),
        writePipelineLayout_.get(),
        readPipelineLayout_.get(),
        static_cast<uint32_t>(kind),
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

WGPURenderPipeline SDFFieldPipelines::effectPipeline(uint32_t kind, WGPUTextureFormat format, bool blends) {
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | (static_cast<uint64_t>(kind) << 1) | (blends ? 1 : 0);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second.get();
    }
    if (kind >= 4) {
        return nullptr;
    }
    WGPURenderPipeline created = nullptr;
    withEffectDescriptor(
        device_,
        shader_.get(),
        effectPipelineLayouts_[kind].get(),
        kind,
        format,
        blends,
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

void SDFFieldPipelines::prepareAsync(WGPUTextureFormat intermediateFormat, PipelinePreparation &preparation) {
    for (const ElementFragment kind : {ElementFragment::write, ElementFragment::unionTexture, ElementFragment::subtractionTexture}) {
        const uint64_t key = (uint64_t{1} << 40) | static_cast<uint64_t>(kind);
        if (pipelines_.contains(key)) {
            continue;
        }
        if (!withElementDescriptor(
                shader_.get(),
                writePipelineLayout_.get(),
                readPipelineLayout_.get(),
                static_cast<uint32_t>(kind),
                [&](const WGPURenderPipelineDescriptor &descriptor) {
                    preparation.createRenderPipeline(descriptor, [this, key](RenderPipelineHandle handle) {
                        pipelines_.try_emplace(key, std::move(handle));
                    });
                }
            )) {
            preparation.noteFailure();
        }
    }
    const auto enqueueEffect = [&](uint32_t kind, WGPUTextureFormat format, bool blends) {
        if (format == WGPUTextureFormat_Undefined || (blends && !supportsBlending(device_, format))) {
            return;
        }
        const uint64_t key = (static_cast<uint64_t>(format) << 8) | (static_cast<uint64_t>(kind) << 1) | (blends ? 1 : 0);
        if (pipelines_.contains(key)) {
            return;
        }
        if (!withEffectDescriptor(
                device_,
                shader_.get(),
                effectPipelineLayouts_[kind].get(),
                kind,
                format,
                blends,
                [&](const WGPURenderPipelineDescriptor &descriptor) {
                    preparation.createRenderPipeline(descriptor, [this, key](RenderPipelineHandle handle) {
                        pipelines_.try_emplace(key, std::move(handle));
                    });
                }
            )) {
            preparation.noteFailure();
        }
    };
    enqueueEffect(0, WGPUTextureFormat_RGBA16Float, false);
    for (const WGPUTextureFormat format : {intermediateFormat, WGPUTextureFormat_RGBA16Float}) {
        for (uint32_t kind = 1; kind <= 2; ++kind) {
            enqueueEffect(kind, format, false);
            enqueueEffect(kind, format, true);
        }
        enqueueEffect(3, format, false);
    }
}

bool SDFFieldPipelines::drawField(
    BlurContext &context,
    const rendering::SDFFieldDraw &draw,
    const SurfaceRef &target,
    std::string &failure
) {
    const Texture *targetTexture = texture(target);
    if (!targetTexture) {
        failure = "the field surface is missing";
        return false;
    }
    const uint32_t scissorWidth = std::min(draw.scissorWidth, targetTexture->width());
    const uint32_t scissorHeight = std::min(draw.scissorHeight, targetTexture->height());
    rendering::SDFFieldDraw clampedDraw = draw;
    clampedDraw.scissorWidth = scissorWidth;
    clampedDraw.scissorHeight = scissorHeight;
    const std::vector<rendering::SDFFieldPassBatch> batches = rendering::sdfFieldPassBatches(clampedDraw);

    std::vector<bool> elementReads(draw.elements.size(), false);
    for (const rendering::SDFFieldPassBatch &batch : batches) {
        for (const rendering::SDFFieldElementStep &step : batch.steps) {
            elementReads[step.elementIndex] = step.readsCopy;
        }
    }

    // Each element's two draws: its corner function over `vertices`, the box function over `boxVertices`.
    struct ElementDraw {
        WGPURenderPipeline pipeline = nullptr;
        bool reads = false;
        std::array<std::shared_ptr<BindGroupHandle>, 2> groups;
        std::array<uint32_t, 2> counts{};
        std::array<UploadAllocation, 2> vertices;
        std::array<UploadAllocation, 2> uniforms;
    };
    std::vector<ElementDraw> draws;
    draws.reserve(draw.elements.size());
    for (size_t index = 0; index < draw.elements.size(); ++index) {
        const rendering::SDFElementDraw &element = draw.elements[index];
        ElementDraw item;
        const bool readsCopy = elementReads[index];
        const ElementFragment kind = !readsCopy                                           ? ElementFragment::write
            : element.blendMode == rendering::SDFElementBlend::Subtraction                ? ElementFragment::subtractionTexture
                                                                                          : ElementFragment::unionTexture;
        item.pipeline = elementPipeline(kind);
        item.reads = readsCopy;
        if (!item.pipeline) {
            failure = "an SDF element pipeline is missing";
            return false;
        }
        for (size_t box = 0; box < 2; ++box) {
            const auto &vertices = box ? element.boxVertices : element.vertices;
            if (vertices.empty()) {
                continue;
            }
            const SDFElementData uniforms = sdfElementData(element, box != 0);
            const size_t vertexBytes = vertices.size() * sizeof(rendering::SDFElementVertex);
            const size_t bucketedBytes = bucketedElementCount(vertices.size()) * sizeof(rendering::SDFElementVertex);
            item.vertices[box] = uploadBucketed(context, vertices.data(), vertexBytes, bucketedBytes);
            item.uniforms[box] = upload(context, &uniforms, sizeof(uniforms));
            if (!item.vertices[box] || !item.uniforms[box]) {
                failure = "upload memory is exhausted";
                return false;
            }
            item.counts[box] = static_cast<uint32_t>(vertices.size());
        }
        draws.push_back(std::move(item));
    }

    FrameEncoder &encoder = context.encoder;
    const auto openPass = [&](rendering::LoadAction load) {
        return encoder.beginDraw({target, load, rendering::StoreAction::store, {0, 0, 0, 0}});
    };
    const auto encodeElement = [&](size_t operation, ElementDraw &item, const SurfaceRef &copy) -> bool {
        for (size_t box = 0; box < 2; ++box) {
            if (item.counts[box] == 0) {
                continue;
            }
            WGPUBindGroupLayout groupLayout = item.reads ? readLayout_.get() : writeLayout_.get();
            Texture *copyTexture = item.reads ? texture(copy) : nullptr;
            BindGroupKey key;
            key.layout = reinterpret_cast<uintptr_t>(groupLayout);
            key.words[0] = item.vertices[box].bufferId;
            key.words[1] = item.vertices[box].size;
            key.words[2] = item.uniforms[box].bufferId;
            key.words[3] = item.uniforms[box].size;
            key.words[4] = copyTexture ? copyTexture->id() : 0;
            auto group = bindGroups_.get(device_, groupLayout, key, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
                entries[0] = staticBufferEntry(0, item.vertices[box]);
                entries[1] = staticBufferEntry(1, item.uniforms[box]);
                if (item.reads) {
                    entries[2] = WGPU_BIND_GROUP_ENTRY_INIT;
                    entries[2].binding = 2;
                    entries[2].textureView = copyTexture->view();
                    return 3;
                }
                return 2;
            });
            if (!group) {
                return false;
            }
            const std::array<uint32_t, 2> offsets = {
                static_cast<uint32_t>(item.vertices[box].offset),
                static_cast<uint32_t>(item.uniforms[box].offset),
            };
            const WGPURenderPipeline pipeline = item.pipeline;
            const uint32_t count = item.counts[box];
            encoder.addDraw(operation, {copy}, [pipeline, group, offsets, count, scissorWidth, scissorHeight](WGPURenderPassEncoder pass, const DrawTarget &) {
                wgpuRenderPassEncoderSetScissorRect(pass, 0, 0, scissorWidth, scissorHeight);
                wgpuRenderPassEncoderSetPipeline(pass, pipeline);
                wgpuRenderPassEncoderSetBindGroup(pass, 0, group->get(), 2, offsets.data());
                wgpuRenderPassEncoderDraw(pass, count, 1, 0, 0);
            });
        }
        return true;
    };
    SurfaceRef copy;
    for (size_t batchIndex = 0; batchIndex < batches.size(); ++batchIndex) {
        const rendering::SDFFieldPassBatch &batch = batches[batchIndex];
        if (batchIndex > 0 && batch.needsCopy && scissorWidth > 0 && scissorHeight > 0 && !batch.copyRects.empty()) {
            if (!copy) {
                copy = context.acquire(scissorWidth, scissorHeight, WGPUTextureFormat_RGBA16Float, TextureUsage::ShaderRead);
                if (!copy) {
                    failure = "the field's copy could not be allocated";
                    return false;
                }
            }
            std::vector<rendering::BlitStep> blitSteps;
            blitSteps.reserve(batch.copyRects.size());
            for (const rendering::PixelBounds &rect : batch.copyRects) {
                blitSteps.push_back(rendering::BlitStep::copy(
                    target,
                    static_cast<uint32_t>(rect.x),
                    static_cast<uint32_t>(rect.y),
                    static_cast<uint32_t>(rect.width),
                    static_cast<uint32_t>(rect.height),
                    copy,
                    static_cast<uint32_t>(rect.x),
                    static_cast<uint32_t>(rect.y)
                ));
            }
            encoder.appendBlit(std::move(blitSteps));
        }
        const size_t operation = openPass(batchIndex == 0 ? rendering::LoadAction::clear : rendering::LoadAction::load);
        if (scissorWidth > 0 && scissorHeight > 0) {
            for (const rendering::SDFFieldElementStep &step : batch.steps) {
                ElementDraw &item = draws[step.elementIndex];
                if (!encodeElement(operation, item, item.reads ? copy : nullptr)) {
                    encoder.endDraw(operation);
                    if (copy) {
                        context.release(copy);
                    }
                    failure = "an SDF element bind group could not be created";
                    return false;
                }
            }
        }
        encoder.endDraw(operation);
    }
    if (copy) {
        context.release(copy);
    }
    return true;
}

SurfaceRef SDFFieldPipelines::drawEffect(
    BlurContext &context,
    const rendering::SDFEffectDraws &draws,
    const rendering::RenderContent &field,
    const std::array<uint32_t, 4> &scissor,
    size_t width,
    size_t height,
    WGPUTextureView placeholder,
    std::string &failure
) {
    const WGPUTextureFormat format = textureFormat(draws.format, context.capabilities);
    if (format == WGPUTextureFormat_Undefined || width == 0 || height == 0) {
        failure = "the effect's format or size is invalid";
        return nullptr;
    }
    Texture *fieldTexture = texture(field.surface);
    const WGPUTextureView fieldView = fieldTexture ? fieldTexture->view() : placeholder;
    struct EffectDraw {
        WGPURenderPipeline pipeline = nullptr;
        std::shared_ptr<BindGroupHandle> group;
        uint32_t dynamicOffset = 0;
    };
    std::vector<EffectDraw> encoded;
    for (const SDFEffectOperationData &operation : sdfEffectOperations(draws)) {
        EffectDraw item;
        item.pipeline = effectPipeline(operation.kind, format, draws.blends);
        if (!item.pipeline) {
            failure = "an SDF effect pipeline is missing";
            return nullptr;
        }
        const UploadAllocation uniforms = upload(context, operation.uniforms.data(), operation.uniforms.size());
        if (!uniforms) {
            failure = "upload memory is exhausted";
            return nullptr;
        }
        WGPUBindGroupLayout effectLayout = effectLayouts_[operation.kind].get();
        BindGroupKey key;
        key.layout = reinterpret_cast<uintptr_t>(effectLayout);
        key.words[0] = fieldTexture ? fieldTexture->id() : kPlaceholderViewId;
        key.words[1] = uniforms.bufferId;
        key.words[2] = uniforms.size;
        item.group = bindGroups_.get(device_, effectLayout, key, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
            entries[0] = WGPU_BIND_GROUP_ENTRY_INIT;
            entries[0].binding = 3;
            entries[0].textureView = fieldView;
            entries[1] = WGPU_BIND_GROUP_ENTRY_INIT;
            entries[1].binding = 4;
            entries[1].sampler = nearest_.get();
            entries[2] = staticBufferEntry(5 + operation.kind, uniforms);
            return 3;
        });
        if (!item.group) {
            failure = "an SDF effect bind group could not be created";
            return nullptr;
        }
        item.dynamicOffset = static_cast<uint32_t>(uniforms.offset);
        encoded.push_back(std::move(item));
    }
    const SurfaceRef output = context.acquire(width, height, format, TextureUsage::RenderTarget | TextureUsage::ShaderRead);
    if (!output) {
        failure = "the effect's surface could not be allocated";
        return nullptr;
    }
    // The scissor, within the output.
    const uint32_t x = std::min<uint32_t>(scissor[0], static_cast<uint32_t>(width));
    const uint32_t y = std::min<uint32_t>(scissor[1], static_cast<uint32_t>(height));
    const uint32_t w = std::min<uint32_t>(scissor[2], static_cast<uint32_t>(width) - x);
    const uint32_t h = std::min<uint32_t>(scissor[3], static_cast<uint32_t>(height) - y);
    const size_t operation = context.encoder.beginDraw({output, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 0, 0, 0}});
    if (w > 0 && h > 0) {
        for (const EffectDraw &item : encoded) {
            context.encoder.addDraw(operation, {field.surface}, [item, x, y, w, h](WGPURenderPassEncoder pass, const DrawTarget &) {
                wgpuRenderPassEncoderSetScissorRect(pass, x, y, w, h);
                wgpuRenderPassEncoderSetPipeline(pass, item.pipeline);
                wgpuRenderPassEncoderSetBindGroup(pass, 0, item.group->get(), 1, &item.dynamicOffset);
                wgpuRenderPassEncoderDraw(pass, 4, 1, 0, 0);
            });
        }
    }
    context.encoder.endDraw(operation);
    return output;
}

} // namespace ipr::webgpu
