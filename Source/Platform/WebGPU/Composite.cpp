//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/Composite.h"
#include "Diagnostics/Diagnostics.h"
#include "Rendering/GradientDraw.h"
#include "Rendering/HalfPrecision.h"
#include "Rendering/RasterGeometry.h"
#include "Rendering/Shadow/ShadowDraw.h"
#include "WebGPU/PixelFormat.h"
#include "WebGPU/SDF/SDFFieldPass.h"
#include "WebGPU/ShaderSources.h"
#include "WebGPU/Texture.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>

namespace ipr::webgpu {

using rendering::CompositeVariant;

namespace {

constexpr const char *kCategory = "WebGPU";

uint64_t pipelineKey(WGPUTextureFormat format, CompositingMode mode, CompositeVariant variant, bool solid, bool opaque) {
    // An opaque batch is a plain source-over draw without blending; its mode and variant are fixed.
    const uint64_t kind = opaque ? 64 + (solid ? 1 : 0)
                                 : (static_cast<uint64_t>(mode) * rendering::kCompositeVariantCount + static_cast<uint64_t>(variant)) * 2 +
            (solid ? 1 : 0);
    return (static_cast<uint64_t>(format) << 8) | kind;
}

std::array<float, 4> floats(double a, double b, double c, double d) {
    return {static_cast<float>(a), static_cast<float>(b), static_cast<float>(c), static_cast<float>(d)};
}

uint64_t alignUp(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

} // namespace

RoundedClipData roundedClipData(const rendering::RoundedClip &clip, double divisorX, double divisorY) {
    RoundedClipData data{};
    data.bounds = floats(clip.center.x, clip.center.y, clip.halfSize.width, clip.halfSize.height);
    data.radii = floats(clip.radii.topLeft, clip.radii.bottomLeft, clip.radii.bottomRight, clip.radii.topRight);
    data.blendX = floats(clip.blend[0].x, clip.blend[1].x, clip.blend[2].x, clip.blend[3].x);
    data.blendY = floats(clip.blend[0].y, clip.blend[1].y, clip.blend[2].y, clip.blend[3].y);
    data.continuous = clip.curve == CornerCurve::Continuous ? 1u : 0u;
    data.maskRegionCount = clip.maskRegionCount;
    data.scale = {static_cast<float>(clip.scale.width / divisorX), static_cast<float>(clip.scale.height / divisorY)};
    for (size_t index = 0; index < clip.maskRegionCount; ++index) {
        const Rect &region = clip.maskRegions[index];
        data.maskRegions[index] =
            floats(region.origin.x, region.origin.y, region.origin.x + region.size.width, region.origin.y + region.size.height);
    }
    return data;
}

CompositePipelines::CompositePipelines(WGPUDevice device) : device_(device) {
    const std::string code = std::string(kRoundedClipCoverageShader) + kSamplingShader + kCompositeShader;
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = {code.data(), code.size()};
    WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shaderDescriptor.nextInChain = &source.chain;
    shaderDescriptor.label = stringView("IPR composite");
    shader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shaderDescriptor));

    WGPUBindGroupLayoutEntry clipEntry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    clipEntry.binding = 0;
    clipEntry.visibility = WGPUShaderStage_Fragment;
    clipEntry.buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    clipEntry.buffer.hasDynamicOffset = true;
    clipEntry.buffer.minBindingSize = sizeof(RoundedClipData);
    WGPUBindGroupLayoutDescriptor clipDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    clipDescriptor.entryCount = 1;
    clipDescriptor.entries = &clipEntry;
    clipLayout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &clipDescriptor));

    WGPUBindGroupLayoutEntry sourceEntries[2] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    sourceEntries[0].binding = 0;
    sourceEntries[0].visibility = WGPUShaderStage_Fragment;
    sourceEntries[0].texture.sampleType = WGPUTextureSampleType_Float;
    sourceEntries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
    sourceEntries[1].binding = 1;
    sourceEntries[1].visibility = WGPUShaderStage_Fragment;
    sourceEntries[1].sampler.type = WGPUSamplerBindingType_Filtering;
    WGPUBindGroupLayoutDescriptor sourceDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    sourceDescriptor.entryCount = 2;
    sourceDescriptor.entries = sourceEntries;
    sourceLayout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &sourceDescriptor));

    WGPUBindGroupLayout layouts[] = {clipLayout_.get(), sourceLayout_.get()};
    WGPUPipelineLayoutDescriptor layoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layoutDescriptor.bindGroupLayoutCount = 2;
    layoutDescriptor.bindGroupLayouts = layouts;
    layout_ = decltype(layout_)(wgpuDeviceCreatePipelineLayout(device_, &layoutDescriptor));

    // Shadows: the composite module followed by the shadow functions, and group 1 extended by the
    // punchout source, the Gaussian sampler and the shadow's parameters.
    const std::string shadowCode =
        std::string(kRoundedClipCoverageShader) + kSamplingShader + kCompositeShader + kAnalyticImageShader + kShadowCompositeShader;
    WGPUShaderSourceWGSL shadowSource = WGPU_SHADER_SOURCE_WGSL_INIT;
    shadowSource.code = {shadowCode.data(), shadowCode.size()};
    WGPUShaderModuleDescriptor shadowDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shadowDescriptor.nextInChain = &shadowSource.chain;
    shadowDescriptor.label = stringView("IPR shadow composite");
    shadowShader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shadowDescriptor));
    WGPUBindGroupLayoutEntry shadowEntries[5];
    for (uint32_t binding = 0; binding < 5; ++binding) {
        shadowEntries[binding] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        shadowEntries[binding].binding = binding;
        shadowEntries[binding].visibility = WGPUShaderStage_Fragment;
    }
    shadowEntries[0].texture.sampleType = WGPUTextureSampleType_Float;
    shadowEntries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
    shadowEntries[1].sampler.type = WGPUSamplerBindingType_Filtering;
    shadowEntries[2].texture.sampleType = WGPUTextureSampleType_Float;
    shadowEntries[2].texture.viewDimension = WGPUTextureViewDimension_2D;
    shadowEntries[3].sampler.type = WGPUSamplerBindingType_Filtering;
    shadowEntries[4].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    shadowEntries[4].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    shadowEntries[4].buffer.hasDynamicOffset = true;
    shadowEntries[4].buffer.minBindingSize = sizeof(ShadowParameters);
    WGPUBindGroupLayoutDescriptor shadowLayoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    shadowLayoutDescriptor.entryCount = 5;
    shadowLayoutDescriptor.entries = shadowEntries;
    shadowSourceLayout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &shadowLayoutDescriptor));
    WGPUBindGroupLayout shadowLayouts[] = {clipLayout_.get(), shadowSourceLayout_.get()};
    WGPUPipelineLayoutDescriptor shadowPipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    shadowPipelineLayoutDescriptor.bindGroupLayoutCount = 2;
    shadowPipelineLayoutDescriptor.bindGroupLayouts = shadowLayouts;
    shadowPipelineLayout_ = decltype(shadowPipelineLayout_)(wgpuDeviceCreatePipelineLayout(device_, &shadowPipelineLayoutDescriptor));

    // Color-matrix draws: the composite module followed by the color operation, and group 1 extended by
    // the matrix draw's parameters.
    const std::string colorMatrixCode = std::string(kRoundedClipCoverageShader) + kSamplingShader + kCompositeShader +
        kAnalyticImageShader + kColorOperationShader + kCompositeColorMatrixShader;
    WGPUShaderSourceWGSL colorMatrixSource = WGPU_SHADER_SOURCE_WGSL_INIT;
    colorMatrixSource.code = {colorMatrixCode.data(), colorMatrixCode.size()};
    WGPUShaderModuleDescriptor colorMatrixDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    colorMatrixDescriptor.nextInChain = &colorMatrixSource.chain;
    colorMatrixDescriptor.label = stringView("IPR color matrix composite");
    colorMatrixShader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &colorMatrixDescriptor));
    WGPUBindGroupLayoutEntry colorMatrixEntries[3] = {sourceEntries[0], sourceEntries[1], WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    colorMatrixEntries[2].binding = 2;
    colorMatrixEntries[2].visibility = WGPUShaderStage_Fragment;
    colorMatrixEntries[2].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    colorMatrixEntries[2].buffer.hasDynamicOffset = true;
    WGPUBindGroupLayoutDescriptor colorMatrixLayoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    colorMatrixLayoutDescriptor.entryCount = 3;
    colorMatrixLayoutDescriptor.entries = colorMatrixEntries;
    colorMatrixSourceLayout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &colorMatrixLayoutDescriptor));
    WGPUBindGroupLayout colorMatrixLayouts[] = {clipLayout_.get(), colorMatrixSourceLayout_.get()};
    WGPUPipelineLayoutDescriptor colorMatrixPipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    colorMatrixPipelineLayoutDescriptor.bindGroupLayoutCount = 2;
    colorMatrixPipelineLayoutDescriptor.bindGroupLayouts = colorMatrixLayouts;
    colorMatrixPipelineLayout_ =
        decltype(colorMatrixPipelineLayout_)(wgpuDeviceCreatePipelineLayout(device_, &colorMatrixPipelineLayoutDescriptor));

    // Gradient fills: the composite module followed by the gradient fragment, and group 1 extended by the
    // noise tile and the fill's parameters.
    const std::string gradientCode = std::string(kRoundedClipCoverageShader) + kSamplingShader + kCompositeShader + kCompositeGradientShader;
    WGPUShaderSourceWGSL gradientSource = WGPU_SHADER_SOURCE_WGSL_INIT;
    gradientSource.code = {gradientCode.data(), gradientCode.size()};
    WGPUShaderModuleDescriptor gradientDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    gradientDescriptor.nextInChain = &gradientSource.chain;
    gradientDescriptor.label = stringView("IPR gradient composite");
    gradientShader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &gradientDescriptor));
    WGPUBindGroupLayoutEntry gradientEntries[4] = {sourceEntries[0], sourceEntries[1], WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    gradientEntries[2].binding = 2;
    gradientEntries[2].visibility = WGPUShaderStage_Fragment;
    gradientEntries[2].texture.sampleType = WGPUTextureSampleType_Float;
    gradientEntries[2].texture.viewDimension = WGPUTextureViewDimension_2D;
    gradientEntries[3].binding = 3;
    gradientEntries[3].visibility = WGPUShaderStage_Fragment;
    gradientEntries[3].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    gradientEntries[3].buffer.hasDynamicOffset = true;
    WGPUBindGroupLayoutDescriptor gradientLayoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    gradientLayoutDescriptor.entryCount = 4;
    gradientLayoutDescriptor.entries = gradientEntries;
    gradientSourceLayout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &gradientLayoutDescriptor));
    WGPUBindGroupLayout gradientLayouts[] = {clipLayout_.get(), gradientSourceLayout_.get()};
    WGPUPipelineLayoutDescriptor gradientPipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    gradientPipelineLayoutDescriptor.bindGroupLayoutCount = 2;
    gradientPipelineLayoutDescriptor.bindGroupLayouts = gradientLayouts;
    gradientPipelineLayout_ = decltype(gradientPipelineLayout_)(wgpuDeviceCreatePipelineLayout(device_, &gradientPipelineLayoutDescriptor));

    // Masked layers' entries: the composite module followed by the masked fragment, and group 1 extended by the
    // mask surface, its linear sampler and the mask's parameters.
    const std::string maskCode = std::string(kRoundedClipCoverageShader) + kSamplingShader + kCompositeShader + kCompositeMaskShader;
    WGPUShaderSourceWGSL maskSource = WGPU_SHADER_SOURCE_WGSL_INIT;
    maskSource.code = {maskCode.data(), maskCode.size()};
    WGPUShaderModuleDescriptor maskDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    maskDescriptor.nextInChain = &maskSource.chain;
    maskDescriptor.label = stringView("IPR masked composite");
    maskShader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &maskDescriptor));
    WGPUBindGroupLayoutEntry maskEntries[5] = {sourceEntries[0], sourceEntries[1], sourceEntries[0], sourceEntries[1],
        WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    maskEntries[2].binding = 2;
    maskEntries[3].binding = 3;
    maskEntries[4].binding = 4;
    maskEntries[4].visibility = WGPUShaderStage_Fragment;
    maskEntries[4].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    maskEntries[4].buffer.hasDynamicOffset = true;
    WGPUBindGroupLayoutDescriptor maskLayoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    maskLayoutDescriptor.entryCount = 5;
    maskLayoutDescriptor.entries = maskEntries;
    maskSourceLayout_ = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &maskLayoutDescriptor));
    WGPUBindGroupLayout maskLayouts[] = {clipLayout_.get(), maskSourceLayout_.get()};
    WGPUPipelineLayoutDescriptor maskPipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    maskPipelineLayoutDescriptor.bindGroupLayoutCount = 2;
    maskPipelineLayoutDescriptor.bindGroupLayouts = maskLayouts;
    maskPipelineLayout_ = decltype(maskPipelineLayout_)(wgpuDeviceCreatePipelineLayout(device_, &maskPipelineLayoutDescriptor));

    const std::string sdfEffectCode = std::string(kRoundedClipCoverageShader) + kSamplingShader + kCompositeShader +
        kAnalyticImageShader + kColorOperationShader + kSDFElementShader + kSDFEffectShader + kCompositeSDFEffectShader;
    WGPUShaderSourceWGSL sdfEffectSource = WGPU_SHADER_SOURCE_WGSL_INIT;
    sdfEffectSource.code = {sdfEffectCode.data(), sdfEffectCode.size()};
    WGPUShaderModuleDescriptor sdfEffectDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    sdfEffectDescriptor.nextInChain = &sdfEffectSource.chain;
    sdfEffectDescriptor.label = stringView("IPR SDF effect composite");
    sdfEffectShader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &sdfEffectDescriptor));
    for (uint32_t kind = 0; kind < 4; ++kind) {
        WGPUBindGroupLayoutEntry entries[4] = {sourceEntries[0], sourceEntries[1], WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
        entries[2].binding = 2 + kind;
        entries[2].visibility = WGPUShaderStage_Fragment;
        entries[2].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        entries[2].buffer.hasDynamicOffset = true;
        entries[3].binding = 6;
        entries[3].visibility = WGPUShaderStage_Fragment;
        entries[3].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        entries[3].buffer.hasDynamicOffset = true;
        WGPUBindGroupLayoutDescriptor layoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        layoutDescriptor.entryCount = 4;
        layoutDescriptor.entries = entries;
        sdfEffectSourceLayouts_[kind] = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &layoutDescriptor));
        WGPUBindGroupLayout layouts[] = {clipLayout_.get(), sdfEffectSourceLayouts_[kind].get()};
        WGPUPipelineLayoutDescriptor pipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pipelineLayoutDescriptor.bindGroupLayoutCount = 2;
        pipelineLayoutDescriptor.bindGroupLayouts = layouts;
        sdfEffectPipelineLayouts_[kind] =
            decltype(sdfEffectPipelineLayouts_)::value_type(wgpuDeviceCreatePipelineLayout(device_, &pipelineLayoutDescriptor));
    }
}

namespace {

/// The instance layout (`CompositeInstanceData`), one attribute per field, in `attributes`.
void instanceAttributes(WGPUVertexAttribute (&attributes)[11]) {
    const auto attribute = [&](uint32_t location, WGPUVertexFormat attributeFormat, uint64_t offset) {
        attributes[location] = WGPU_VERTEX_ATTRIBUTE_INIT;
        attributes[location].shaderLocation = location;
        attributes[location].format = attributeFormat;
        attributes[location].offset = offset;
    };
    attribute(0, WGPUVertexFormat_Float32x4, offsetof(CompositeInstanceData, atlasRect));
    attribute(1, WGPUVertexFormat_Float32x4, offsetof(CompositeInstanceData, sampleRect));
    attribute(2, WGPUVertexFormat_Float32x4, offsetof(CompositeInstanceData, positionRect));
    attribute(3, WGPUVertexFormat_Float32x4, offsetof(CompositeInstanceData, pieceRect));
    attribute(4, WGPUVertexFormat_Float32x4, offsetof(CompositeInstanceData, pixelMap));
    attribute(5, WGPUVertexFormat_Float32x4, offsetof(CompositeInstanceData, edgeCoverage));
    attribute(6, WGPUVertexFormat_Float32x4, offsetof(CompositeInstanceData, tint));
    attribute(7, WGPUVertexFormat_Float32x2, offsetof(CompositeInstanceData, localSize));
    attribute(8, WGPUVertexFormat_Float32, offsetof(CompositeInstanceData, opacity));
    attribute(9, WGPUVertexFormat_Uint32, offsetof(CompositeInstanceData, clipOffset));
    attribute(10, WGPUVertexFormat_Uint32, offsetof(CompositeInstanceData, clipCount));
}

/// Blend state for a compositing mode (matching Metal's `compositeBlendFactors`): source-over
/// (one, one - s_a), destination-out (zero, one - s_a), destination-in (zero, s_a), and multiply
/// (destination colour, zero).
WGPUBlendState compositeBlend(CompositingMode mode) {
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    switch (mode) {
        case CompositingMode::SourceOver:
            blend.color = {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha};
            blend.alpha = {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha};
            break;
        case CompositingMode::DestinationOut:
            blend.color = {WGPUBlendOperation_Add, WGPUBlendFactor_Zero, WGPUBlendFactor_OneMinusSrcAlpha};
            blend.alpha = {WGPUBlendOperation_Add, WGPUBlendFactor_Zero, WGPUBlendFactor_OneMinusSrcAlpha};
            break;
        case CompositingMode::DestinationIn:
            blend.color = {WGPUBlendOperation_Add, WGPUBlendFactor_Zero, WGPUBlendFactor_SrcAlpha};
            blend.alpha = {WGPUBlendOperation_Add, WGPUBlendFactor_Zero, WGPUBlendFactor_SrcAlpha};
            break;
        case CompositingMode::Multiply:
            blend.color = {WGPUBlendOperation_Add, WGPUBlendFactor_Dst, WGPUBlendFactor_Zero};
            blend.alpha = {WGPUBlendOperation_Add, WGPUBlendFactor_DstAlpha, WGPUBlendFactor_Zero};
            break;
    }
    return blend;
}

constexpr std::array<CompositingMode, 4> kCompositingModes = {
    CompositingMode::SourceOver,
    CompositingMode::DestinationOut,
    CompositingMode::DestinationIn,
    CompositingMode::Multiply,
};

constexpr std::array<const char *, 4> kSDFEffectFragments = {
    "compositeSDFGlassDisplacementFragment",
    "compositeSDFKeyFillHighlightFragment",
    "compositeSDFDiffuseKeyFillHighlightFragment",
    "compositeSDFVisualizationFragment",
};

template <typename Action>
bool withShadowPipelineDescriptor(
    WGPUDevice device,
    WGPUShaderModule shader,
    WGPUPipelineLayout layout,
    WGPUTextureFormat format,
    CompositingMode mode,
    bool mesh,
    Action &&action
) {
    if (!shader || !layout || format == WGPUTextureFormat_Undefined || !supportsBlending(device, format)) {
        return false;
    }
    WGPUVertexAttribute attributes[11];
    instanceAttributes(attributes);
    WGPUVertexBufferLayout buffers[2] = {WGPU_VERTEX_BUFFER_LAYOUT_INIT, WGPU_VERTEX_BUFFER_LAYOUT_INIT};
    WGPUVertexBufferLayout &instances = buffers[mesh ? 1 : 0];
    instances.stepMode = WGPUVertexStepMode_Instance;
    instances.arrayStride = sizeof(CompositeInstanceData);
    instances.attributeCount = 11;
    instances.attributes = attributes;
    // A mesh's vertices (`rendering::ShadowVertex`): position, primary and source coordinates.
    WGPUVertexAttribute meshAttributes[3];
    for (uint32_t index = 0; index < 3; ++index) {
        meshAttributes[index] = WGPU_VERTEX_ATTRIBUTE_INIT;
        meshAttributes[index].shaderLocation = 11 + index;
        meshAttributes[index].format = WGPUVertexFormat_Float32x2;
        meshAttributes[index].offset = index * 8;
    }
    if (mesh) {
        buffers[0].stepMode = WGPUVertexStepMode_Vertex;
        buffers[0].arrayStride = sizeof(rendering::ShadowVertex);
        buffers[0].attributeCount = 3;
        buffers[0].attributes = meshAttributes;
    }
    WGPUBlendState blend = compositeBlend(mode);
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.blend = &blend;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = shader;
    fragment.entryPoint = stringView(mesh ? "layerShadowMeshCompositeFragment" : "layerShadowCompositeFragment");
    fragment.targetCount = 1;
    fragment.targets = &target;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView(mesh ? "IPR shadow mesh" : "IPR shadow");
    descriptor.layout = layout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView(mesh ? "layerShadowMeshVertex" : "compositeVertex");
    descriptor.vertex.bufferCount = mesh ? 2 : 1;
    descriptor.vertex.buffers = buffers;
    descriptor.primitive.topology = mesh ? WGPUPrimitiveTopology_TriangleList : WGPUPrimitiveTopology_TriangleStrip;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragment;
    action(descriptor);
    return true;
}

template <typename Action>
bool withExtendedCompositeDescriptor(
    WGPUDevice device,
    WGPUShaderModule shader,
    WGPUPipelineLayout layout,
    const char *fragmentEntryPoint,
    const char *label,
    WGPUTextureFormat format,
    CompositingMode mode,
    Action &&action
) {
    if (!shader || !layout || format == WGPUTextureFormat_Undefined || !supportsBlending(device, format)) {
        return false;
    }
    WGPUVertexAttribute attributes[11];
    instanceAttributes(attributes);
    WGPUVertexBufferLayout instances = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    instances.stepMode = WGPUVertexStepMode_Instance;
    instances.arrayStride = sizeof(CompositeInstanceData);
    instances.attributeCount = 11;
    instances.attributes = attributes;
    WGPUBlendState blend = compositeBlend(mode);
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.blend = &blend;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = shader;
    fragment.entryPoint = stringView(fragmentEntryPoint);
    fragment.targetCount = 1;
    fragment.targets = &target;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView(label);
    descriptor.layout = layout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView("compositeVertex");
    descriptor.vertex.bufferCount = 1;
    descriptor.vertex.buffers = &instances;
    descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragment;
    action(descriptor);
    return true;
}

template <typename Action>
bool withBaseCompositeDescriptor(
    WGPUDevice device,
    WGPUShaderModule shader,
    WGPUPipelineLayout layout,
    WGPUTextureFormat format,
    CompositingMode mode,
    CompositeVariant variant,
    bool solid,
    bool opaque,
    Action &&action
) {
    if (!shader || !layout || format == WGPUTextureFormat_Undefined || (!opaque && !supportsBlending(device, format))) {
        return false;
    }
    WGPUVertexAttribute attributes[11];
    instanceAttributes(attributes);
    WGPUVertexBufferLayout instances = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    instances.stepMode = WGPUVertexStepMode_Instance;
    instances.arrayStride = sizeof(CompositeInstanceData);
    instances.attributeCount = 11;
    instances.attributes = attributes;

    // An opaque batch does not blend.
    WGPUBlendState blend = compositeBlend(mode);
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.blend = opaque ? nullptr : &blend;
    target.writeMask = WGPUColorWriteMask_All;

    WGPUConstantEntry constants[2] = {WGPU_CONSTANT_ENTRY_INIT, WGPU_CONSTANT_ENTRY_INIT};
    constants[0].key = stringView("variant");
    constants[0].value = static_cast<double>(opaque ? CompositeVariant::Plain : variant);
    constants[1].key = stringView("solid");
    constants[1].value = solid ? 1.0 : 0.0;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = shader;
    fragment.entryPoint = stringView("compositeFragment");
    fragment.constantCount = 2;
    fragment.constants = constants;
    fragment.targetCount = 1;
    fragment.targets = &target;

    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView(rendering::compositeVariantName(variant));
    descriptor.layout = layout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView("compositeVertex");
    descriptor.vertex.bufferCount = 1;
    descriptor.vertex.buffers = &instances;
    descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragment;
    action(descriptor);
    return true;
}

} // namespace

WGPURenderPipeline CompositePipelines::shadowPipeline(WGPUTextureFormat format, CompositingMode mode, bool mesh) {
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | (static_cast<uint64_t>(mode) << 1) | (mesh ? 1 : 0);
    const auto found = shadowPipelines_.find(key);
    if (found != shadowPipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withShadowPipelineDescriptor(
        device_,
        shadowShader_.get(),
        shadowPipelineLayout_.get(),
        format,
        mode,
        mesh,
        [&](const WGPURenderPipelineDescriptor &descriptor) {
            created = wgpuDeviceCreateRenderPipeline(device_, &descriptor);
        }
    );
    if (!created) {
        return nullptr;
    }
    shadowPipelines_.emplace(key, RenderPipelineHandle(created));
    return created;
}

WGPURenderPipeline CompositePipelines::colorMatrixPipeline(WGPUTextureFormat format, CompositingMode mode) {
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(mode);
    const auto found = colorMatrixPipelines_.find(key);
    if (found != colorMatrixPipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withExtendedCompositeDescriptor(
        device_,
        colorMatrixShader_.get(),
        colorMatrixPipelineLayout_.get(),
        "compositeColorMatrixFragment",
        "IPR color matrix composite",
        format,
        mode,
        [&](const WGPURenderPipelineDescriptor &descriptor) {
            created = wgpuDeviceCreateRenderPipeline(device_, &descriptor);
        }
    );
    if (!created) {
        return nullptr;
    }
    colorMatrixPipelines_.emplace(key, RenderPipelineHandle(created));
    return created;
}

WGPURenderPipeline CompositePipelines::gradientPipeline(WGPUTextureFormat format, CompositingMode mode) {
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(mode);
    const auto found = gradientPipelines_.find(key);
    if (found != gradientPipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withExtendedCompositeDescriptor(
        device_,
        gradientShader_.get(),
        gradientPipelineLayout_.get(),
        "compositeGradientFragment",
        "IPR gradient composite",
        format,
        mode,
        [&](const WGPURenderPipelineDescriptor &descriptor) {
            created = wgpuDeviceCreateRenderPipeline(device_, &descriptor);
        }
    );
    if (!created) {
        return nullptr;
    }
    gradientPipelines_.emplace(key, RenderPipelineHandle(created));
    return created;
}

WGPURenderPipeline CompositePipelines::maskedPipeline(WGPUTextureFormat format, CompositingMode mode) {
    const uint64_t key = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(mode);
    const auto found = maskPipelines_.find(key);
    if (found != maskPipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withExtendedCompositeDescriptor(
        device_,
        maskShader_.get(),
        maskPipelineLayout_.get(),
        "compositeMaskedFragment",
        "IPR masked composite",
        format,
        mode,
        [&](const WGPURenderPipelineDescriptor &descriptor) {
            created = wgpuDeviceCreateRenderPipeline(device_, &descriptor);
        }
    );
    if (!created) {
        return nullptr;
    }
    maskPipelines_.emplace(key, RenderPipelineHandle(created));
    return created;
}

WGPUSampler CompositePipelines::repeatingSampler() {
    if (!repeatingSampler_) {
        WGPUSamplerDescriptor descriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
        descriptor.addressModeU = WGPUAddressMode_Repeat;
        descriptor.addressModeV = WGPUAddressMode_Repeat;
        descriptor.minFilter = WGPUFilterMode_Linear;
        descriptor.magFilter = WGPUFilterMode_Linear;
        descriptor.mipmapFilter = WGPUMipmapFilterMode_Nearest;
        descriptor.lodMaxClamp = 0.0f;
        repeatingSampler_ = SamplerHandle(wgpuDeviceCreateSampler(device_, &descriptor));
    }
    return repeatingSampler_.get();
}

WGPUTextureView CompositePipelines::gradientNoiseView() {
    if (!gradientNoiseView_) {
        using rendering::kGradientNoiseWidth;
        WGPUTextureDescriptor descriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
        descriptor.label = stringView("IPR gradient noise");
        descriptor.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        descriptor.size = {kGradientNoiseWidth, kGradientNoiseWidth, 1};
        descriptor.format = WGPUTextureFormat_BGRA8Unorm;
        gradientNoise_ = TextureHandle(wgpuDeviceCreateTexture(device_, &descriptor));
        if (!gradientNoise_) {
            return nullptr;
        }
        WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        destination.texture = gradientNoise_.get();
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.bytesPerRow = kGradientNoiseWidth * 4;
        layout.rowsPerImage = kGradientNoiseWidth;
        const WGPUExtent3D extent = {kGradientNoiseWidth, kGradientNoiseWidth, 1};
        const auto &noise = rendering::gradientNoiseTexels();
        WGPUQueue queue = wgpuDeviceGetQueue(device_);
        wgpuQueueWriteTexture(queue, &destination, noise.data(), noise.size(), &layout,
            &extent);
        wgpuQueueRelease(queue);
        gradientNoiseView_ = TextureViewHandle(wgpuTextureCreateView(gradientNoise_.get(), nullptr));
    }
    return gradientNoiseView_.get();
}

WGPURenderPipeline CompositePipelines::sdfEffectPipeline(WGPUTextureFormat format, CompositingMode mode, uint32_t kind) {
    const uint64_t key = (static_cast<uint64_t>(format) << 16) | (static_cast<uint64_t>(mode) << 8) | kind;
    const auto found = sdfEffectPipelines_.find(key);
    if (found != sdfEffectPipelines_.end()) {
        return found->second.get();
    }
    if (kind >= kSDFEffectFragments.size()) {
        return nullptr;
    }
    WGPURenderPipeline created = nullptr;
    withExtendedCompositeDescriptor(
        device_,
        sdfEffectShader_.get(),
        sdfEffectPipelineLayouts_[kind].get(),
        kSDFEffectFragments[kind],
        kSDFEffectFragments[kind],
        format,
        mode,
        [&](const WGPURenderPipelineDescriptor &descriptor) {
            created = wgpuDeviceCreateRenderPipeline(device_, &descriptor);
        }
    );
    if (!created) {
        return nullptr;
    }
    sdfEffectPipelines_.emplace(key, RenderPipelineHandle(created));
    return created;
}

WGPUSampler CompositePipelines::gaussianSampler() {
    if (!gaussianSampler_) {
        WGPUSamplerDescriptor descriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
        descriptor.addressModeU = WGPUAddressMode_ClampToEdge;
        descriptor.addressModeV = WGPUAddressMode_ClampToEdge;
        descriptor.minFilter = WGPUFilterMode_Linear;
        descriptor.magFilter = WGPUFilterMode_Linear;
        descriptor.mipmapFilter = WGPUMipmapFilterMode_Linear;
        descriptor.maxAnisotropy = 8;
        gaussianSampler_ = SamplerHandle(wgpuDeviceCreateSampler(device_, &descriptor));
    }
    return gaussianSampler_.get();
}

bool CompositePipelines::prepare(WGPUTextureFormat format) {
    bool prepared = true;
    for (const CompositingMode mode : {CompositingMode::SourceOver, CompositingMode::DestinationOut}) {
        for (size_t variant = 0; variant < rendering::kCompositeVariantCount; ++variant) {
            for (const bool solid : {false, true}) {
                prepared = pipeline(format, mode, static_cast<CompositeVariant>(variant), solid, false) && prepared;
            }
        }
    }
    for (const bool solid : {false, true}) {
        prepared = pipeline(format, CompositingMode::SourceOver, CompositeVariant::Plain, solid, true) && prepared;
    }
    return prepared;
}

void CompositePipelines::prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation) {
    repeatingSampler();
    gradientNoiseView();
    gaussianSampler();
    transparentView();
    for (const ContentFilter minification : {ContentFilter::Linear, ContentFilter::Nearest, ContentFilter::Trilinear}) {
        for (const ContentFilter magnification : {ContentFilter::Linear, ContentFilter::Nearest}) {
            for (const bool mipmapped : {false, true}) {
                sampler(minification, magnification, mipmapped);
            }
        }
    }
    if (format == WGPUTextureFormat_Undefined) {
        return;
    }
    for (const bool solid : {false, true}) {
        const uint64_t key = pipelineKey(format, CompositingMode::SourceOver, CompositeVariant::Plain, solid, true);
        if (!pipelines_.contains(key)) {
            if (!withBaseCompositeDescriptor(
                    device_,
                    shader_.get(),
                    layout_.get(),
                    format,
                    CompositingMode::SourceOver,
                    CompositeVariant::Plain,
                    solid,
                    true,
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
    if (!supportsBlending(device_, format)) {
        return;
    }
    for (const CompositingMode mode : kCompositingModes) {
        for (size_t variantIndex = 0; variantIndex < rendering::kCompositeVariantCount; ++variantIndex) {
            const auto variant = static_cast<CompositeVariant>(variantIndex);
            for (const bool solid : {false, true}) {
                const uint64_t key = pipelineKey(format, mode, variant, solid, false);
                if (!pipelines_.contains(key)) {
                    if (!withBaseCompositeDescriptor(
                            device_,
                            shader_.get(),
                            layout_.get(),
                            format,
                            mode,
                            variant,
                            solid,
                            false,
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
        }
        for (const bool mesh : {false, true}) {
            const uint64_t shadowKey = (static_cast<uint64_t>(format) << 8) | (static_cast<uint64_t>(mode) << 1) | (mesh ? 1 : 0);
            if (!shadowPipelines_.contains(shadowKey)) {
                if (!withShadowPipelineDescriptor(
                        device_,
                        shadowShader_.get(),
                        shadowPipelineLayout_.get(),
                        format,
                        mode,
                        mesh,
                        [&](const WGPURenderPipelineDescriptor &descriptor) {
                            preparation.createRenderPipeline(descriptor, [this, shadowKey](RenderPipelineHandle handle) {
                                shadowPipelines_.try_emplace(shadowKey, std::move(handle));
                            });
                        }
                    )) {
                    preparation.noteFailure();
                }
            }
        }
        const uint64_t modeKey = (static_cast<uint64_t>(format) << 8) | static_cast<uint64_t>(mode);
        if (!colorMatrixPipelines_.contains(modeKey)) {
            if (!withExtendedCompositeDescriptor(
                    device_,
                    colorMatrixShader_.get(),
                    colorMatrixPipelineLayout_.get(),
                    "compositeColorMatrixFragment",
                    "IPR color matrix composite",
                    format,
                    mode,
                    [&](const WGPURenderPipelineDescriptor &descriptor) {
                        preparation.createRenderPipeline(descriptor, [this, modeKey](RenderPipelineHandle handle) {
                            colorMatrixPipelines_.try_emplace(modeKey, std::move(handle));
                        });
                    }
                )) {
                preparation.noteFailure();
            }
        }
        if (!gradientPipelines_.contains(modeKey)) {
            if (!withExtendedCompositeDescriptor(
                    device_,
                    gradientShader_.get(),
                    gradientPipelineLayout_.get(),
                    "compositeGradientFragment",
                    "IPR gradient composite",
                    format,
                    mode,
                    [&](const WGPURenderPipelineDescriptor &descriptor) {
                        preparation.createRenderPipeline(descriptor, [this, modeKey](RenderPipelineHandle handle) {
                            gradientPipelines_.try_emplace(modeKey, std::move(handle));
                        });
                    }
                )) {
                preparation.noteFailure();
            }
        }
        if (!maskPipelines_.contains(modeKey)) {
            if (!withExtendedCompositeDescriptor(
                    device_,
                    maskShader_.get(),
                    maskPipelineLayout_.get(),
                    "compositeMaskedFragment",
                    "IPR masked composite",
                    format,
                    mode,
                    [&](const WGPURenderPipelineDescriptor &descriptor) {
                        preparation.createRenderPipeline(descriptor, [this, modeKey](RenderPipelineHandle handle) {
                            maskPipelines_.try_emplace(modeKey, std::move(handle));
                        });
                    }
                )) {
                preparation.noteFailure();
            }
        }
        for (uint32_t kind = 0; kind < kSDFEffectFragments.size(); ++kind) {
            const uint64_t effectKey = (static_cast<uint64_t>(format) << 16) | (static_cast<uint64_t>(mode) << 8) | kind;
            if (!sdfEffectPipelines_.contains(effectKey)) {
                if (!withExtendedCompositeDescriptor(
                        device_,
                        sdfEffectShader_.get(),
                        sdfEffectPipelineLayouts_[kind].get(),
                        kSDFEffectFragments[kind],
                        kSDFEffectFragments[kind],
                        format,
                        mode,
                        [&](const WGPURenderPipelineDescriptor &descriptor) {
                            preparation.createRenderPipeline(descriptor, [this, effectKey](RenderPipelineHandle handle) {
                                sdfEffectPipelines_.try_emplace(effectKey, std::move(handle));
                            });
                        }
                    )) {
                    preparation.noteFailure();
                }
            }
        }
    }
}

WGPURenderPipeline CompositePipelines::pipeline(
    WGPUTextureFormat format,
    CompositingMode mode,
    CompositeVariant variant,
    bool solid,
    bool opaque
) {
    const uint64_t key = pipelineKey(format, mode, variant, solid, opaque);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withBaseCompositeDescriptor(
        device_,
        shader_.get(),
        layout_.get(),
        format,
        mode,
        variant,
        solid,
        opaque,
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

WGPUSampler CompositePipelines::sampler(ContentFilter minification, ContentFilter magnification, bool mipmapped) {
    const bool trilinear = mipmapped && minification == ContentFilter::Trilinear;
    const size_t index = (minification == ContentFilter::Nearest ? 1 : 0) + (magnification == ContentFilter::Nearest ? 2 : 0) +
        (trilinear ? 4 : 0);
    SamplerHandle &sampler = samplers_[index];
    if (!sampler) {
        WGPUSamplerDescriptor descriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
        descriptor.addressModeU = WGPUAddressMode_ClampToEdge;
        descriptor.addressModeV = WGPUAddressMode_ClampToEdge;
        descriptor.minFilter = minification == ContentFilter::Nearest ? WGPUFilterMode_Nearest : WGPUFilterMode_Linear;
        descriptor.magFilter = magnification == ContentFilter::Nearest ? WGPUFilterMode_Nearest : WGPUFilterMode_Linear;
        // A linear or nearest minification reads level 0.
        descriptor.mipmapFilter = trilinear ? WGPUMipmapFilterMode_Linear : WGPUMipmapFilterMode_Nearest;
        descriptor.lodMaxClamp = trilinear ? 32.0f : 0.0f;
        sampler = SamplerHandle(wgpuDeviceCreateSampler(device_, &descriptor));
    }
    return sampler.get();
}

WGPUTextureView CompositePipelines::transparentView() {
    if (!transparentView_) {
        // WebGPU initializes texture contents to zero: transparent black.
        WGPUTextureDescriptor descriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
        descriptor.label = stringView("IPR transparent placeholder");
        descriptor.usage = WGPUTextureUsage_TextureBinding;
        descriptor.size = {1, 1, 1};
        descriptor.format = WGPUTextureFormat_RGBA8Unorm;
        transparent_ = TextureHandle(wgpuDeviceCreateTexture(device_, &descriptor));
        transparentView_ = TextureViewHandle(wgpuTextureCreateView(transparent_.get(), nullptr));
    }
    return transparentView_.get();
}

PreparedCompositeRun prepareCompositeRun(
    const rendering::CompositeRun &run,
    std::span<const rendering::CompositeBatch> batches,
    WGPUTextureFormat format,
    WGPUDevice device,
    CompositePipelines &pipelines,
    UploadArena &uploads,
    uint32_t storageOffsetAlignment
) {
    PreparedCompositeRun prepared;
    const double renderScale = run.renderScale;
    const Point translation = run.translation;
    const double originX = run.surfaceOriginX;
    const double originY = run.surfaceOriginY;

    // One instanced draw per batch the backend draws.
    struct BatchDraw {
        WGPURenderPipeline pipeline = nullptr;
        std::shared_ptr<BindGroupHandle> source;
        std::array<uint32_t, 2> dynamicOffsets{};
        uint32_t dynamicOffsetCount = 0;
        uint32_t firstInstance = 0;
        uint32_t instanceCount = 0;
        /// A punchout shadow's indexed mesh and the scissor bounding it (x, y, width, height).
        bool mesh = false;
        UploadAllocation meshVertices;
        UploadAllocation meshIndices;
        uint32_t indexCount = 0;
        std::array<double, 4> meshScissor{};
    };
    struct RunDraw {
        UploadAllocation instances;
        std::shared_ptr<BindGroupHandle> clips;
        uint32_t clipDynamicOffset = 0;
        std::vector<BatchDraw> batches;
        uint32_t scissorWidth = 0;
        uint32_t scissorHeight = 0;
    };
    if (run.scissorWidth == 0 || run.scissorHeight == 0) {
        prepared.draw = [](WGPURenderPassEncoder, const DrawTarget &) {};
        return prepared;
    }
    auto draw = std::make_shared<RunDraw>();
    draw->scissorWidth = run.scissorWidth;
    draw->scissorHeight = run.scissorHeight;
    // A group surface's run carries coordinates in the destination's pixel space. WebGPU forbids negative
    // or out-of-bounds viewports (`x < 0` or `x + width > attachmentWidth`, which locks WebKit's command
    // encoder), so clip space is computed directly against the surface's extent at minus its origin.
    const bool groupSurface = originX != 0 || originY != 0 ||
        run.targetPixelSize.width != static_cast<double>(run.scissorWidth) ||
        run.targetPixelSize.height != static_cast<double>(run.scissorHeight);
    const Size clipTargetSize = groupSurface
        ? Size{static_cast<double>(run.scissorWidth), static_cast<double>(run.scissorHeight)}
        : run.targetPixelSize;

    BindGroupCache &bindGroups = pipelines.bindGroups();
    std::vector<CompositeInstanceData> instances;
    std::vector<RoundedClipData> clips;
    for (const rendering::CompositeBatch &batch : batches) {
        const rendering::CompositeBatchKey &key = batch.key;
        const rendering::ShadowDraw *shadow = key.shadowDraw.get();
        const bool mesh = shadow && shadow->drawsMesh();
        WGPURenderPipeline pipeline = nullptr;
        // An SDF effect draws one pipeline per operation, made below.
        const rendering::SDFEffectDraw *effect = key.sdfEffectDraw.get();
        std::vector<BatchDraw> effectDraws;
        if (effect) {
            if (!effect->encoded && effect->draws) {
                effect->encoded = std::make_shared<std::vector<SDFEffectOperationData>>(sdfEffectOperations(*effect->draws));
            }
            const auto *operations = static_cast<const std::vector<SDFEffectOperationData> *>(effect->encoded.get());
            for (size_t index = 0; operations && index < operations->size(); ++index) {
                BatchDraw operationDraw;
                operationDraw.pipeline = pipelines.sdfEffectPipeline(format, key.compositingMode, (*operations)[index].kind);
                if (!operationDraw.pipeline) {
                    effectDraws.clear();
                    break;
                }
                effectDraws.push_back(std::move(operationDraw));
            }
            pipeline = effectDraws.empty() ? nullptr : effectDraws.front().pipeline;
        } else {
            pipeline = shadow                ? pipelines.shadowPipeline(format, key.compositingMode, mesh)
                : key.colorMatrixDraw       ? pipelines.colorMatrixPipeline(format, key.compositingMode)
                : key.gradientDraw          ? pipelines.gradientPipeline(format, key.compositingMode)
                : key.maskDraw              ? pipelines.maskedPipeline(format, key.compositingMode)
                                            : pipelines.pipeline(format, key.compositingMode, key.variant, key.solid, key.opaque);
        }
        // The sampled surface: the entry's (a shadow's lookup or path mask), or the placeholder a solid
        // fill and an analytic shadow bind.
        Texture *sourceTexture = nullptr;
        uint64_t viewId = 0;
        if (key.solid || !key.texture) {
            if (pipelines.transparentView()) {
                viewId = kTransparentViewId;
            }
        } else if ((sourceTexture = webgpu::texture(batch.items.front().content->surface)) != nullptr) {
            viewId = sourceTexture->id();
            prepared.reads.push_back(batch.items.front().content->surface);
        }
        if (!pipeline || viewId == 0) {
            ++prepared.unsupportedBatches;
            continue;
        }
        const auto resolveView = [&]() {
            return sourceTexture ? sourceTexture->view() : pipelines.transparentView();
        };
        BatchDraw batchDraw;
        batchDraw.pipeline = pipeline;
        batchDraw.firstInstance = static_cast<uint32_t>(instances.size());
        const WGPUSampler sampler = pipelines.sampler(key.minificationFilter, key.magnificationFilter, key.mipmapped);
        const uint64_t samplerId = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(sampler));
        if (effect) {
            const auto &operations = *static_cast<const std::vector<SDFEffectOperationData> *>(effect->encoded.get());
            const auto &content = *batch.items.front().content;
            const Size inputSize = content.sdfEffect ? content.sdfEffect->inputPixelSize : Size{};
            const std::array<float, 4> inputPixelSize = {static_cast<float>(inputSize.width), static_cast<float>(inputSize.height), 0, 0};
            const UploadAllocation sizeData = uploads.allocate(sizeof(inputPixelSize), storageOffsetAlignment);
            bool encoded = static_cast<bool>(sizeData);
            if (sizeData) {
                std::memcpy(sizeData.bytes, inputPixelSize.data(), sizeof(inputPixelSize));
            }
            const WGPUSampler nearest = pipelines.sampler(ContentFilter::Nearest, ContentFilter::Nearest, false);
            for (size_t index = 0; encoded && index < effectDraws.size(); ++index) {
                const SDFEffectOperationData &operation = operations[index];
                const UploadAllocation uniformData = uploads.allocate(alignUp(operation.uniforms.size(), 16), storageOffsetAlignment);
                if (!uniformData) {
                    encoded = false;
                    break;
                }
                std::memset(uniformData.bytes, 0, uniformData.size);
                std::memcpy(uniformData.bytes, operation.uniforms.data(), operation.uniforms.size());
                WGPUBindGroupLayout layout = pipelines.sdfEffectLayout(operation.kind);
                BindGroupKey groupKey;
                groupKey.layout = reinterpret_cast<uintptr_t>(layout);
                groupKey.words[0] = viewId;
                groupKey.words[1] = uniformData.bufferId;
                groupKey.words[2] = uniformData.size;
                groupKey.words[3] = sizeData.bufferId;
                groupKey.words[4] = sizeData.size;
                effectDraws[index].source = bindGroups.get(device, layout, groupKey, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
                    for (size_t slot = 0; slot < 4; ++slot) {
                        entries[slot] = WGPU_BIND_GROUP_ENTRY_INIT;
                    }
                    entries[0].binding = 0;
                    entries[0].textureView = resolveView();
                    entries[1].binding = 1;
                    entries[1].sampler = nearest;
                    entries[2].binding = 2 + operation.kind;
                    entries[2].buffer = uniformData.buffer;
                    entries[2].offset = 0;
                    entries[2].size = uniformData.size;
                    entries[3].binding = 6;
                    entries[3].buffer = sizeData.buffer;
                    entries[3].offset = 0;
                    entries[3].size = sizeData.size;
                    return 4;
                });
                if (!effectDraws[index].source) {
                    encoded = false;
                    break;
                }
                effectDraws[index].dynamicOffsets = {
                    static_cast<uint32_t>(uniformData.offset),
                    static_cast<uint32_t>(sizeData.offset),
                };
                effectDraws[index].dynamicOffsetCount = 2;
            }
            if (!encoded) {
                ++prepared.unsupportedBatches;
                continue;
            }
        } else if (const auto &matrix = key.colorMatrixDraw) {
            struct ColorMatrixDrawParameters {
                std::array<std::array<float, 4>, 5> columns;
                uint32_t operation;
                std::array<uint32_t, 3> padding;
            };
            static_assert(sizeof(ColorMatrixDrawParameters) == 96, "WGSL's storage layout of ColorMatrixDrawParameters");
            const ColorMatrixDrawParameters parameters{matrix->columns, static_cast<uint32_t>(matrix->operation), {}};
            const UploadAllocation parameterData = uploads.allocate(sizeof(parameters), storageOffsetAlignment);
            if (!parameterData) {
                ++prepared.unsupportedBatches;
                continue;
            }
            std::memcpy(parameterData.bytes, &parameters, sizeof(parameters));
            WGPUBindGroupLayout layout = pipelines.colorMatrixLayout();
            BindGroupKey groupKey;
            groupKey.layout = reinterpret_cast<uintptr_t>(layout);
            groupKey.words[0] = viewId;
            groupKey.words[1] = samplerId;
            groupKey.words[2] = parameterData.bufferId;
            groupKey.words[3] = parameterData.size;
            batchDraw.source = bindGroups.get(device, layout, groupKey, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
                for (size_t slot = 0; slot < 3; ++slot) {
                    entries[slot] = WGPU_BIND_GROUP_ENTRY_INIT;
                }
                entries[0].binding = 0;
                entries[0].textureView = resolveView();
                entries[1].binding = 1;
                entries[1].sampler = sampler;
                entries[2].binding = 2;
                entries[2].buffer = parameterData.buffer;
                entries[2].offset = 0;
                entries[2].size = parameterData.size;
                return 3;
            });
            if (!batchDraw.source) {
                ++prepared.unsupportedBatches;
                continue;
            }
            batchDraw.dynamicOffsets[0] = static_cast<uint32_t>(parameterData.offset);
            batchDraw.dynamicOffsetCount = 1;
        } else if (const auto &gradient = key.gradientDraw) {
            // Gradient fill parameters: coordinate function and dither noise scale.
            struct GradientDrawParameters {
                std::array<float, 4> coordinates;
                uint32_t function;
                float noiseScale;
                std::array<uint32_t, 2> padding;
            };
            static_assert(sizeof(GradientDrawParameters) == 32, "WGSL's storage layout of GradientDrawParameters");
            const float step = rendering::gradientNoiseStep(corePixelFormat(format));
            WGPUTextureView noise = pipelines.gradientNoiseView();
            const float noiseScale = noise ? (gradient->noiseAmplitude * step) : 0.0f;
            const GradientDrawParameters parameters{gradient->coordinates, static_cast<uint32_t>(gradient->function), noiseScale, {}};
            const UploadAllocation parameterData = uploads.allocate(sizeof(parameters), storageOffsetAlignment);
            if (!parameterData) {
                ++prepared.unsupportedBatches;
                continue;
            }
            std::memcpy(parameterData.bytes, &parameters, sizeof(parameters));
            const WGPUSampler gradientSampler = gradient->function == rendering::GradientCoordinateFunction::conic
                ? pipelines.repeatingSampler()
                : pipelines.sampler(ContentFilter::Linear, ContentFilter::Linear, false);
            WGPUBindGroupLayout layout = pipelines.gradientLayout();
            BindGroupKey groupKey;
            groupKey.layout = reinterpret_cast<uintptr_t>(layout);
            groupKey.words[0] = viewId;
            groupKey.words[1] = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(gradientSampler));
            groupKey.words[2] = noise ? kGradientNoiseViewId : kTransparentViewId;
            groupKey.words[3] = parameterData.bufferId;
            groupKey.words[4] = parameterData.size;
            batchDraw.source = bindGroups.get(device, layout, groupKey, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
                for (size_t slot = 0; slot < 4; ++slot) {
                    entries[slot] = WGPU_BIND_GROUP_ENTRY_INIT;
                }
                entries[0].binding = 0;
                entries[0].textureView = resolveView();
                entries[1].binding = 1;
                entries[1].sampler = gradientSampler;
                entries[2].binding = 2;
                entries[2].textureView = noise ? noise : pipelines.transparentView();
                entries[3].binding = 3;
                entries[3].buffer = parameterData.buffer;
                entries[3].offset = 0;
                entries[3].size = parameterData.size;
                return 4;
            });
            if (!batchDraw.source) {
                ++prepared.unsupportedBatches;
                continue;
            }
            batchDraw.dynamicOffsets[0] = static_cast<uint32_t>(parameterData.offset);
            batchDraw.dynamicOffsetCount = 1;
        } else if (const auto &mask = key.maskDraw) {
            // A masked layer's entry (Metal's masked batch): the mask surface and its texture-coordinate map.
            struct LayerMaskParameters {
                std::array<float, 4> transform;
                std::array<float, 4> sampleRect;
                uint32_t inverts;
                std::array<uint32_t, 3> padding;
            };
            static_assert(sizeof(LayerMaskParameters) == 48, "WGSL's storage layout of LayerMaskParameters");
            Texture *maskTexture = webgpu::texture(mask->surface);
            const UploadAllocation parameterData = uploads.allocate(sizeof(LayerMaskParameters), storageOffsetAlignment);
            if (!maskTexture || !parameterData) {
                ++prepared.unsupportedBatches;
                continue;
            }
            prepared.reads.push_back(mask->surface);
            const Rect &rect = mask->sampleRect;
            const LayerMaskParameters parameters{
                floats(mask->transform[0], mask->transform[1], mask->transform[2], mask->transform[3]),
                floats(rect.origin.x, rect.origin.y, rect.origin.x + rect.size.width, rect.origin.y + rect.size.height),
                mask->inverts ? 1u : 0u,
                {},
            };
            std::memcpy(parameterData.bytes, &parameters, sizeof(parameters));
            const WGPUSampler linearSampler = pipelines.sampler(ContentFilter::Linear, ContentFilter::Linear, false);
            WGPUBindGroupLayout layout = pipelines.maskLayout();
            BindGroupKey groupKey;
            groupKey.layout = reinterpret_cast<uintptr_t>(layout);
            groupKey.words[0] = viewId;
            groupKey.words[1] = samplerId;
            groupKey.words[2] = maskTexture->id();
            groupKey.words[3] = parameterData.bufferId;
            groupKey.words[4] = parameterData.size;
            batchDraw.source = bindGroups.get(device, layout, groupKey, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
                for (size_t slot = 0; slot < 5; ++slot) {
                    entries[slot] = WGPU_BIND_GROUP_ENTRY_INIT;
                }
                entries[0].binding = 0;
                entries[0].textureView = resolveView();
                entries[1].binding = 1;
                entries[1].sampler = sampler;
                entries[2].binding = 2;
                entries[2].textureView = maskTexture->view();
                entries[3].binding = 3;
                entries[3].sampler = linearSampler;
                entries[4].binding = 4;
                entries[4].buffer = parameterData.buffer;
                entries[4].offset = 0;
                entries[4].size = parameterData.size;
                return 5;
            });
            if (!batchDraw.source) {
                ++prepared.unsupportedBatches;
                continue;
            }
            batchDraw.dynamicOffsets[0] = static_cast<uint32_t>(parameterData.offset);
            batchDraw.dynamicOffsetCount = 1;
        } else if (!shadow) {
            WGPUBindGroupLayout layout = pipelines.sourceLayout();
            BindGroupKey groupKey;
            groupKey.layout = reinterpret_cast<uintptr_t>(layout);
            groupKey.words[0] = viewId;
            groupKey.words[1] = samplerId;
            batchDraw.source = bindGroups.get(device, layout, groupKey, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
                entries[0] = WGPU_BIND_GROUP_ENTRY_INIT;
                entries[0].binding = 0;
                entries[0].textureView = resolveView();
                entries[1] = WGPU_BIND_GROUP_ENTRY_INIT;
                entries[1].binding = 1;
                entries[1].sampler = sampler;
                return 2;
            });
            if (!batchDraw.source) {
                ++prepared.unsupportedBatches;
                continue;
            }
        } else {
            // Metal's shadow batch: its uniforms, punchout input and mesh.
            ShadowParameters parameters{};
            parameters.color = shadow->color;
            parameters.coefficients = shadow->coefficients;
            parameters.sourceRect = shadow->sourceRect;
            parameters.kind = static_cast<uint32_t>(shadow->kind);
            parameters.inverted = shadow->inverted ? 1 : 0;
            parameters.punchout = shadow->punchout ? 1 : 0;
            parameters.sourceKind = static_cast<uint32_t>(shadow->sourceKind);
            parameters.sourceParameters = shadow->sourceParameters;
            if (mesh) {
                const rendering::RenderContent &entry = *batch.items.front().content;
                const Rect &frame = entry.frame;
                const Rect &atlas = entry.atlasRect;
                const Rect &original = shadow->meshFrame;
                const Size target = clipTargetSize;
                const double sx = frame.size.width / atlas.size.width / original.size.width;
                const double sy = frame.size.height / atlas.size.height / original.size.height;
                const double tx = frame.origin.x - atlas.origin.x * original.size.width * sx - original.origin.x * sx + translation.x;
                const double ty = frame.origin.y - atlas.origin.y * original.size.height * sy - original.origin.y * sy + translation.y;
                const double offsetX = groupSurface ? tx * renderScale - originX : tx * renderScale;
                const double offsetY = groupSurface ? ty * renderScale - originY : ty * renderScale;
                parameters.meshTransform = floats(
                    2 * sx * renderScale / target.width,
                    -2 * sy * renderScale / target.height,
                    2 * offsetX / target.width - 1,
                    1 - 2 * offsetY / target.height
                );
                const double left = std::max(0.0, std::floor((frame.origin.x + translation.x) * renderScale - originX));
                const double top = std::max(0.0, std::floor((frame.origin.y + translation.y) * renderScale - originY));
                const double right = std::min<double>(
                    run.scissorWidth,
                    std::ceil((frame.origin.x + frame.size.width + translation.x) * renderScale - originX)
                );
                const double bottom = std::min<double>(
                    run.scissorHeight,
                    std::ceil((frame.origin.y + frame.size.height + translation.y) * renderScale - originY)
                );
                batchDraw.mesh = true;
                batchDraw.meshScissor = {left, top, std::max(0.0, right - left), std::max(0.0, bottom - top)};
                batchDraw.indexCount = static_cast<uint32_t>(shadow->indices.size());
                batchDraw.meshVertices = uploads.allocate(shadow->vertices.size() * sizeof(rendering::ShadowVertex), 4);
                batchDraw.meshIndices = uploads.allocate((shadow->indices.size() * sizeof(uint16_t) + 3) & ~size_t{3}, 4);
                if (!batchDraw.meshVertices || !batchDraw.meshIndices) {
                    ++prepared.unsupportedBatches;
                    continue;
                }
                std::memcpy(batchDraw.meshVertices.bytes, shadow->vertices.data(), shadow->vertices.size() * sizeof(rendering::ShadowVertex));
                std::memcpy(batchDraw.meshIndices.bytes, shadow->indices.data(), shadow->indices.size() * sizeof(uint16_t));
            }
            const UploadAllocation parameterData = uploads.allocate(sizeof(parameters), storageOffsetAlignment);
            if (!parameterData) {
                ++prepared.unsupportedBatches;
                continue;
            }
            std::memcpy(parameterData.bytes, &parameters, sizeof(parameters));
            Texture *punchoutSource = webgpu::texture(shadow->source);
            uint64_t punchoutSourceId = kTransparentViewId;
            if (punchoutSource) {
                punchoutSourceId = punchoutSource->id();
                prepared.reads.push_back(shadow->source);
            }
            const WGPUSampler gaussianSampler = pipelines.gaussianSampler();
            WGPUBindGroupLayout layout = pipelines.shadowLayout();
            BindGroupKey groupKey;
            groupKey.layout = reinterpret_cast<uintptr_t>(layout);
            groupKey.words[0] = viewId;
            groupKey.words[1] = samplerId;
            groupKey.words[2] = punchoutSourceId;
            groupKey.words[3] = parameterData.bufferId;
            groupKey.words[4] = parameterData.size;
            batchDraw.source = bindGroups.get(device, layout, groupKey, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
                for (uint32_t binding = 0; binding < 5; ++binding) {
                    entries[binding] = WGPU_BIND_GROUP_ENTRY_INIT;
                    entries[binding].binding = binding;
                }
                entries[0].textureView = resolveView();
                entries[1].sampler = sampler;
                entries[2].textureView = punchoutSource ? punchoutSource->view() : pipelines.transparentView();
                entries[3].sampler = gaussianSampler;
                entries[4].buffer = parameterData.buffer;
                entries[4].offset = 0;
                entries[4].size = parameterData.size;
                return 5;
            });
            if (!batchDraw.source) {
                ++prepared.unsupportedBatches;
                continue;
            }
            batchDraw.dynamicOffsets[0] = static_cast<uint32_t>(parameterData.offset);
            batchDraw.dynamicOffsetCount = 1;
        }

        for (const rendering::CompositeDrawItem &item : batch.items) {
            const rendering::RenderContent &content = *item.content;
            const Rect frame(
                content.frame.origin.x + translation.x,
                content.frame.origin.y + translation.y,
                content.frame.size.width,
                content.frame.size.height
            );
            CompositeInstanceData data{};
            if (const auto &color = content.solidColor) {
                data.atlasRect = floats((*color)[0], (*color)[1], (*color)[2], (*color)[3]);
            } else if (content.shadowDraw) {
                // Shadow meshes keep signed and constant analytic UV spans: min and max would reverse the
                // decreasing Gaussian quadrants.
                const Rect &atlas = content.atlasRect;
                data.atlasRect = floats(atlas.origin.x, atlas.origin.y, atlas.origin.x + atlas.size.width, atlas.origin.y + atlas.size.height);
                data.sampleRect = floats(0, 0, 1, 1);
            } else {
                const Rect &atlas = content.atlasRect;
                const Rect &sample = content.sampleRect;
                data.atlasRect = floats(atlas.origin.x, atlas.origin.y, atlas.origin.x + atlas.size.width, atlas.origin.y + atlas.size.height);
                data.sampleRect =
                    floats(sample.origin.x, sample.origin.y, sample.origin.x + sample.size.width, sample.origin.y + sample.size.height);
            }
            if (groupSurface) {
                const double left = frame.origin.x * renderScale - originX;
                const double right = (frame.origin.x + frame.size.width) * renderScale - originX;
                const double top = frame.origin.y * renderScale - originY;
                const double bottom = (frame.origin.y + frame.size.height) * renderScale - originY;
                data.positionRect = floats(
                    left / clipTargetSize.width * 2.0 - 1.0,
                    1.0 - top / clipTargetSize.height * 2.0,
                    right / clipTargetSize.width * 2.0 - 1.0,
                    1.0 - bottom / clipTargetSize.height * 2.0
                );
            } else {
                const rendering::ClipSpaceRect clip = rendering::clipSpaceRect(frame, renderScale, run.targetPixelSize);
                data.positionRect = floats(clip.left, clip.top, clip.right, clip.bottom);
            }
            const auto &piece = item.instance.piece;
            data.pieceRect = floats(piece[0], piece[1], piece[2], piece[3]);
            // The whole quad in target pixels, as the rasterizer places it.
            const double pixelMinX = frame.origin.x * renderScale;
            const double pixelMinY = frame.origin.y * renderScale;
            const double pixelWidth = frame.size.width * renderScale;
            const double pixelHeight = frame.size.height * renderScale;
            data.pixelMap = {
                static_cast<float>(pixelMinX) - static_cast<float>(originX),
                static_cast<float>(pixelMinY) - static_cast<float>(originY),
                pixelWidth != 0 ? static_cast<float>(1.0 / pixelWidth) : 0.0f,
                pixelHeight != 0 ? static_cast<float>(1.0 / pixelHeight) : 0.0f,
            };
            data.edgeCoverage = {content.edgeCoverage[0], content.edgeCoverage[1], content.edgeCoverage[2], content.edgeCoverage[3]};
            data.localSize = {static_cast<float>(content.frame.size.width), static_cast<float>(content.frame.size.height)};
            data.opacity = static_cast<float>(content.opacity);
            data.tint = {content.tint[0], content.tint[1], content.tint[2], 1.0f};
            data.clipOffset = static_cast<uint32_t>(clips.size());
            for (size_t index = 0; index < content.roundedClips.size(); ++index) {
                // Only the clips the instance evaluates (`CompositeInstance::clips`).
                if (index < rendering::kMaxOmittableClips && !(item.instance.clips & (uint32_t{1} << index))) {
                    continue;
                }
                clips.push_back(roundedClipData(content.roundedClips[index]));
            }
            data.clipCount = static_cast<uint32_t>(clips.size()) - data.clipOffset;
            instances.push_back(data);
        }
        batchDraw.instanceCount = static_cast<uint32_t>(instances.size()) - batchDraw.firstInstance;
        if (effect) {
            // Every operation draws the batch's instances, in order.
            for (BatchDraw &operationDraw : effectDraws) {
                operationDraw.firstInstance = batchDraw.firstInstance;
                operationDraw.instanceCount = batchDraw.instanceCount;
                draw->batches.push_back(std::move(operationDraw));
            }
        } else {
            draw->batches.push_back(std::move(batchDraw));
        }
    }

    if (!instances.empty()) {
        draw->instances = uploads.allocate(instances.size() * sizeof(CompositeInstanceData), 4);
        if (clips.empty()) {
            // A binding is never empty.
            clips.emplace_back();
        }
        const uint64_t clipBytes = clips.size() * sizeof(RoundedClipData);
        const uint64_t bucketClipBytes = alignUp(bucketedElementCount(clips.size()) * sizeof(RoundedClipData), 16);
        const UploadAllocation clipData = uploads.allocate(bucketClipBytes, storageOffsetAlignment);
        if (!draw->instances || !clipData) {
            prepared.unsupportedBatches += static_cast<uint32_t>(draw->batches.size());
            draw->batches.clear();
        } else {
            std::memcpy(draw->instances.bytes, instances.data(), draw->instances.size);
            std::memcpy(clipData.bytes, clips.data(), clipBytes);
            WGPUBindGroupLayout clipLayout = pipelines.clipLayout();
            BindGroupKey clipKey;
            clipKey.layout = reinterpret_cast<uintptr_t>(clipLayout);
            clipKey.words[0] = clipData.bufferId;
            clipKey.words[1] = clipData.size;
            draw->clips = bindGroups.get(device, clipLayout, clipKey, [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
                entries[0] = WGPU_BIND_GROUP_ENTRY_INIT;
                entries[0].binding = 0;
                entries[0].buffer = clipData.buffer;
                entries[0].offset = 0;
                entries[0].size = clipData.size;
                return 1;
            });
            draw->clipDynamicOffset = static_cast<uint32_t>(clipData.offset);
            if (!draw->clips) {
                prepared.unsupportedBatches += static_cast<uint32_t>(draw->batches.size());
                draw->batches.clear();
            }
        }
    }

    prepared.draw = [draw](WGPURenderPassEncoder encoder, const DrawTarget &target) {
        if (draw->batches.empty()) {
            return;
        }
        // The run restores the whole target as its scissor; WebGPU keeps both scissor and viewport
        // inside the attachment's extent.
        const uint32_t attachmentWidth = target.texture->width();
        const uint32_t attachmentHeight = target.texture->height();
        const uint32_t width = std::min(draw->scissorWidth, attachmentWidth);
        const uint32_t height = std::min(draw->scissorHeight, attachmentHeight);
        if (width == 0 || height == 0) {
            return;
        }
        wgpuRenderPassEncoderSetScissorRect(encoder, 0, 0, width, height);
        const bool setsViewport = width != attachmentWidth || height != attachmentHeight;
        if (setsViewport) {
            wgpuRenderPassEncoderSetViewport(encoder, 0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1);
        }
        wgpuRenderPassEncoderSetVertexBuffer(encoder, 0, draw->instances.buffer, draw->instances.offset, draw->instances.size);
        wgpuRenderPassEncoderSetBindGroup(encoder, 0, draw->clips->get(), 1, &draw->clipDynamicOffset);
        for (const BatchDraw &batch : draw->batches) {
            const uint32_t *offsets = batch.dynamicOffsetCount > 0 ? batch.dynamicOffsets.data() : nullptr;
            if (!batch.mesh) {
                wgpuRenderPassEncoderSetPipeline(encoder, batch.pipeline);
                wgpuRenderPassEncoderSetBindGroup(encoder, 1, batch.source->get(), batch.dynamicOffsetCount, offsets);
                wgpuRenderPassEncoderDraw(encoder, 4, batch.instanceCount, 0, batch.firstInstance);
                continue;
            }
            // The mesh's vertices at slot 0 and the instances at slot 1, scissored to the mesh's bounds
            // within the run's; then the run's state again.
            const auto clampedEdge = [](double value, uint32_t limit) {
                return static_cast<uint32_t>(std::clamp(value, 0.0, static_cast<double>(limit)));
            };
            const uint32_t left = clampedEdge(batch.meshScissor[0], width);
            const uint32_t top = clampedEdge(batch.meshScissor[1], height);
            const uint32_t right = clampedEdge(batch.meshScissor[0] + batch.meshScissor[2], width);
            const uint32_t bottom = clampedEdge(batch.meshScissor[1] + batch.meshScissor[3], height);
            if (right <= left || bottom <= top) {
                continue;
            }
            wgpuRenderPassEncoderSetPipeline(encoder, batch.pipeline);
            wgpuRenderPassEncoderSetBindGroup(encoder, 1, batch.source->get(), batch.dynamicOffsetCount, offsets);
            wgpuRenderPassEncoderSetScissorRect(encoder, left, top, right - left, bottom - top);
            wgpuRenderPassEncoderSetVertexBuffer(encoder, 0, batch.meshVertices.buffer, batch.meshVertices.offset, batch.meshVertices.size);
            wgpuRenderPassEncoderSetVertexBuffer(encoder, 1, draw->instances.buffer, draw->instances.offset, draw->instances.size);
            wgpuRenderPassEncoderSetIndexBuffer(
                encoder, batch.meshIndices.buffer, WGPUIndexFormat_Uint16, batch.meshIndices.offset, batch.meshIndices.size
            );
            wgpuRenderPassEncoderDrawIndexed(encoder, batch.indexCount, batch.instanceCount, 0, 0, batch.firstInstance);
            wgpuRenderPassEncoderSetVertexBuffer(encoder, 0, draw->instances.buffer, draw->instances.offset, draw->instances.size);
            wgpuRenderPassEncoderSetScissorRect(encoder, 0, 0, width, height);
        }
        if (setsViewport) {
            wgpuRenderPassEncoderSetViewport(
                encoder, 0, 0, static_cast<float>(attachmentWidth), static_cast<float>(attachmentHeight), 0, 1
            );
        }
    };
    return prepared;
}

} // namespace ipr::webgpu
