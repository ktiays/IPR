//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/Composite.h"
#include "Diagnostics/Diagnostics.h"
#include "Rendering/GradientDraw.h"
#include "Rendering/HalfPrecision.h"
#include "Rendering/RasterGeometry.h"
#include "Rendering/Shadow/ShadowDraw.h"
#include "WebGL/SDF/SDFFieldPass.h"
#include "WebGL/ShaderSources.h"
#include "WebGL/Texture.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <string>

namespace ipr::webgl {

using rendering::CompositeVariant;

namespace {

constexpr uint32_t kClipTextureWidth = 1024;
constexpr uint32_t kClipTexels = 9;

std::array<float, 4> floats(double a, double b, double c, double d) {
    return {static_cast<float>(a), static_cast<float>(b), static_cast<float>(c), static_cast<float>(d)};
}

uint64_t alignUp(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

// Program keys: the base variants first, then the families.
constexpr uint64_t kShadowKey = 100;
constexpr uint64_t kShadowMeshKey = 101;
constexpr uint64_t kColorMatrixKey = 102;
constexpr uint64_t kGradientKey = 103;
constexpr uint64_t kMaskKey = 104;
constexpr uint64_t kSDFEffectKey = 110;

uint64_t baseKey(CompositeVariant variant, bool solid) {
    return static_cast<uint64_t>(variant) * 2 + (solid ? 1 : 0);
}

std::vector<ProgramBinding> compositeSamplers() {
    return {
        {"sourceTexture", kSourceUnit},
        {"clipData", kClipUnit},
        {"shadowSource", kSecondaryUnit},
        {"noiseTexture", kSecondaryUnit},
        {"maskTexture", kSecondaryUnit},
        {"gaussianTexture", kGaussianUnit},
    };
}

std::vector<ProgramBinding> compositeBlocks() {
    return {
        {"ShadowParameters", kParameterBinding},
        {"ColorMatrixDrawParameters", kParameterBinding},
        {"GradientDrawParameters", kParameterBinding},
        {"LayerMaskParameters", kParameterBinding},
        {"SDFEffectParameters", kParameterBinding},
        {"SDFInputSize", kInputSizeBinding},
    };
}

void applyFilter(GLuint sampler, ContentFilter minification, ContentFilter magnification, bool trilinear) {
    GLenum minFilter = minification == ContentFilter::Nearest ? GL_NEAREST : GL_LINEAR;
    if (trilinear) {
        minFilter = GL_LINEAR_MIPMAP_LINEAR;
    }
    glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, static_cast<GLint>(minFilter));
    glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, magnification == ContentFilter::Nearest ? GL_NEAREST : GL_LINEAR);
}

void deleteSampler(GLuint &sampler) {
    if (sampler) {
        if (StateCache *state = StateCache::current()) {
            state->forgetSampler(sampler);
        }
        glDeleteSamplers(1, &sampler);
        sampler = 0;
    }
}

void deleteVertexArray(GLuint &array) {
    if (array) {
        if (StateCache *state = StateCache::current()) {
            state->forgetVertexArray(array);
        }
        glDeleteVertexArrays(1, &array);
        array = 0;
    }
}

/// The instance attributes, enabled and instance-stepped in the bound vertex array.
void enableInstanceAttributes() {
    for (GLuint location = 0; location < 11; ++location) {
        glEnableVertexAttribArray(location);
        glVertexAttribDivisor(location, 1);
    }
}

} // namespace

RoundedClipData roundedClipData(const rendering::RoundedClip &clip, double divisorX, double divisorY) {
    RoundedClipData data{};
    data.bounds = floats(clip.center.x, clip.center.y, clip.halfSize.width, clip.halfSize.height);
    data.radii = floats(clip.radii.topLeft, clip.radii.bottomLeft, clip.radii.bottomRight, clip.radii.topRight);
    data.blendX = floats(clip.blend[0].x, clip.blend[1].x, clip.blend[2].x, clip.blend[3].x);
    data.blendY = floats(clip.blend[0].y, clip.blend[1].y, clip.blend[2].y, clip.blend[3].y);
    data.continuous = clip.curve == CornerCurve::Continuous ? 1.0f : 0.0f;
    data.maskRegionCount = static_cast<float>(clip.maskRegionCount);
    data.scale = {static_cast<float>(clip.scale.width / divisorX), static_cast<float>(clip.scale.height / divisorY)};
    for (size_t index = 0; index < clip.maskRegionCount; ++index) {
        const Rect &region = clip.maskRegions[index];
        data.maskRegions[index] =
            floats(region.origin.x, region.origin.y, region.origin.x + region.size.width, region.origin.y + region.size.height);
    }
    return data;
}

BlendState compositeBlend(CompositingMode mode) {
    switch (mode) {
        case CompositingMode::SourceOver:
            return BlendState::factors(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        case CompositingMode::DestinationOut:
            return BlendState::factors(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
        case CompositingMode::DestinationIn:
            return BlendState::factors(GL_ZERO, GL_SRC_ALPHA, GL_ZERO, GL_SRC_ALPHA);
        case CompositingMode::Multiply:
            return BlendState::factors(GL_DST_COLOR, GL_ZERO, GL_DST_ALPHA, GL_ZERO);
    }
    return BlendState::factors(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

// MARK: - Clip table

ClipTable::~ClipTable() {
    if (texture_) {
        if (StateCache *state = StateCache::current()) {
            state->forgetTexture(texture_);
        }
        glDeleteTextures(1, &texture_);
    }
}

uint32_t ClipTable::append(std::span<const RoundedClipData> clips) {
    const uint32_t first = count();
    clips_.insert(clips_.end(), clips.begin(), clips.end());
    return first;
}

void ClipTable::prepare() {
    if (texture_) {
        return;
    }
    rows_ = 16;
    glGenTextures(1, &texture_);
    StateCache *state = StateCache::current();
    state->bindTexture(kTextureUnitCount - 1, texture_);
    state->activeTexture(kTextureUnitCount - 1);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, kClipTextureWidth, static_cast<GLsizei>(rows_));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

void ClipTable::flush() {
    prepare();
    if (clips_.empty()) {
        return;
    }
    const uint64_t texels = static_cast<uint64_t>(clips_.size()) * kClipTexels;
    const uint32_t rows = static_cast<uint32_t>((texels + kClipTextureWidth - 1) / kClipTextureWidth);
    StateCache *state = StateCache::current();
    if (rows > rows_) {
        // Immutable storage cannot grow: a taller texture replaces it.
        uint32_t grown = rows_;
        while (grown < rows) {
            grown *= 2;
        }
        state->forgetTexture(texture_);
        glDeleteTextures(1, &texture_);
        texture_ = 0;
        glGenTextures(1, &texture_);
        state->bindTexture(kTextureUnitCount - 1, texture_);
        state->activeTexture(kTextureUnitCount - 1);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, kClipTextureWidth, static_cast<GLsizei>(grown));
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        rows_ = grown;
    }
    state->bindTexture(kTextureUnitCount - 1, texture_);
    state->activeTexture(kTextureUnitCount - 1);
    // Whole rows: the last one is padded with what the host buffer holds past the clips.
    const size_t rowFloats = static_cast<size_t>(kClipTextureWidth) * 4;
    const size_t floatsUsed = clips_.size() * (sizeof(RoundedClipData) / sizeof(float));
    const size_t fullRows = floatsUsed / rowFloats;
    const auto *data = reinterpret_cast<const float *>(clips_.data());
    if (fullRows > 0) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kClipTextureWidth, static_cast<GLsizei>(fullRows), GL_RGBA, GL_FLOAT, data);
    }
    const size_t remainder = floatsUsed - fullRows * rowFloats;
    if (remainder > 0) {
        glTexSubImage2D(
            GL_TEXTURE_2D,
            0,
            0,
            static_cast<GLint>(fullRows),
            static_cast<GLsizei>(remainder / 4),
            1,
            GL_RGBA,
            GL_FLOAT,
            data + fullRows * rowFloats
        );
    }
}

// MARK: - Programs

CompositePrograms::CompositePrograms(Device &device) : device_(device) {
    glGenVertexArrays(1, &instanceArray_);
    device_.state().bindVertexArray(instanceArray_);
    enableInstanceAttributes();
    glGenVertexArrays(1, &meshArray_);
    device_.state().bindVertexArray(meshArray_);
    enableInstanceAttributes();
    for (GLuint location = 11; location < 14; ++location) {
        glEnableVertexAttribArray(location);
        glVertexAttribDivisor(location, 0);
    }
    device_.state().bindVertexArray(0);
}

CompositePrograms::~CompositePrograms() {
    for (GLuint &sampler : samplers_) {
        deleteSampler(sampler);
    }
    deleteSampler(gaussianSampler_);
    deleteSampler(repeatingSampler_);
    deleteVertexArray(instanceArray_);
    deleteVertexArray(meshArray_);
}

CompositePrograms::Builder CompositePrograms::baseBuilder(CompositeVariant variant, bool solid) const {
    return [variant, solid]() {
        const std::string variantDefine = "IPR_VARIANT " + std::to_string(static_cast<unsigned>(variant)) + "u";
        const std::string solidDefine = std::string("IPR_SOLID ") + (solid ? "1" : "0");
        ProgramDescription description;
        description.label = std::string("composite ") + rendering::compositeVariantName(variant) + (solid ? " solid" : "");
        description.vertex = shaderSource(false, {variantDefine, solidDefine},
            {kCommonShader, kRoundedClipCoverageShader, kSamplingShader, kCompositeShader});
        description.fragment = shaderSource(true, {variantDefine, solidDefine, "IPR_COMPOSITE_MAIN"},
            {kCommonShader, kRoundedClipCoverageShader, kSamplingShader, kCompositeShader});
        description.samplers = compositeSamplers();
        description.blocks = compositeBlocks();
        return description;
    };
}

CompositePrograms::Builder CompositePrograms::shadowBuilder(bool mesh) const {
    return [mesh]() {
        ProgramDescription description;
        description.label = mesh ? "shadow mesh composite" : "shadow composite";
        if (mesh) {
            description.vertex = shaderSource(false, {"IPR_SHADOW_MESH", "IPR_CUSTOM_VERTEX"},
                {kCommonShader, kRoundedClipCoverageShader, kSamplingShader, kCompositeShader, kAnalyticImageShader,
                    kShadowCompositeShader});
            description.fragment = shaderSource(true, {"IPR_SHADOW_MESH"},
                {kCommonShader, kRoundedClipCoverageShader, kSamplingShader, kCompositeShader, kAnalyticImageShader,
                    kShadowCompositeShader});
        } else {
            description.vertex = shaderSource(false, {},
                {kCommonShader, kRoundedClipCoverageShader, kSamplingShader, kCompositeShader, kAnalyticImageShader,
                    kShadowCompositeShader});
            description.fragment = shaderSource(true, {},
                {kCommonShader, kRoundedClipCoverageShader, kSamplingShader, kCompositeShader, kAnalyticImageShader,
                    kShadowCompositeShader});
        }
        description.samplers = compositeSamplers();
        description.blocks = compositeBlocks();
        return description;
    };
}

CompositePrograms::Builder CompositePrograms::extendedBuilder(const char *label, const char *module, const char *dependency) const {
    return [label, module, dependency]() {
        ProgramDescription description;
        description.label = label;
        const char *extra = dependency ? dependency : "";
        description.vertex = shaderSource(false, {},
            {kCommonShader, kRoundedClipCoverageShader, kSamplingShader, kCompositeShader, extra, module});
        description.fragment = shaderSource(true, {},
            {kCommonShader, kRoundedClipCoverageShader, kSamplingShader, kCompositeShader, extra, module});
        description.samplers = compositeSamplers();
        description.blocks = compositeBlocks();
        return description;
    };
}

CompositePrograms::Builder CompositePrograms::sdfEffectBuilder(uint32_t kind) const {
    return [kind]() {
        const std::string kindDefine = "IPR_SDF_EFFECT_KIND " + std::to_string(kind);
        ProgramDescription description;
        description.label = "SDF effect composite " + std::to_string(kind);
        description.vertex = shaderSource(false, {kindDefine},
            {kCommonShader, kRoundedClipCoverageShader, kSamplingShader, kCompositeShader, kSDFElementShader, kSDFEffectShader,
                kCompositeSDFEffectShader});
        description.fragment = shaderSource(true, {kindDefine},
            {kCommonShader, kRoundedClipCoverageShader, kSamplingShader, kCompositeShader, kSDFElementShader, kSDFEffectShader,
                kCompositeSDFEffectShader});
        description.samplers = compositeSamplers();
        description.blocks = compositeBlocks();
        return description;
    };
}

Program *CompositePrograms::program(CompositeVariant variant, bool solid) {
    return programs_.program(baseKey(variant, solid), baseBuilder(variant, solid));
}

Program *CompositePrograms::shadowProgram(bool mesh) {
    return programs_.program(mesh ? kShadowMeshKey : kShadowKey, shadowBuilder(mesh));
}

Program *CompositePrograms::colorMatrixProgram() {
    return programs_.program(kColorMatrixKey, extendedBuilder("color matrix composite", kCompositeColorMatrixShader, kColorOperationShader));
}

Program *CompositePrograms::gradientProgram() {
    return programs_.program(kGradientKey, extendedBuilder("gradient composite", kCompositeGradientShader, nullptr));
}

Program *CompositePrograms::maskedProgram() {
    return programs_.program(kMaskKey, extendedBuilder("masked composite", kCompositeMaskShader, nullptr));
}

Program *CompositePrograms::sdfEffectProgram(uint32_t kind) {
    if (kind >= 4) {
        return nullptr;
    }
    return programs_.program(kSDFEffectKey + kind, sdfEffectBuilder(kind));
}

bool CompositePrograms::prepare() {
    bool prepared = true;
    for (size_t variant = 0; variant < rendering::kCompositeVariantCount; ++variant) {
        for (const bool solid : {false, true}) {
            prepared = program(static_cast<CompositeVariant>(variant), solid) != nullptr && prepared;
        }
    }
    return prepared;
}

void CompositePrograms::prepareAsync(ProgramPreparation &preparation) {
    repeatingSampler();
    gradientNoiseTexture();
    gaussianSampler();
    transparentTexture();
    for (const ContentFilter minification : {ContentFilter::Linear, ContentFilter::Nearest, ContentFilter::Trilinear}) {
        for (const ContentFilter magnification : {ContentFilter::Linear, ContentFilter::Nearest}) {
            for (const bool mipmapped : {false, true}) {
                sampler(minification, magnification, mipmapped);
            }
        }
    }
    auto &pending = preparation.pending();
    for (size_t variant = 0; variant < rendering::kCompositeVariantCount; ++variant) {
        for (const bool solid : {false, true}) {
            programs_.prepare(baseKey(static_cast<CompositeVariant>(variant), solid), baseBuilder(static_cast<CompositeVariant>(variant), solid),
                pending);
        }
    }
    programs_.prepare(kShadowKey, shadowBuilder(false), pending);
    programs_.prepare(kShadowMeshKey, shadowBuilder(true), pending);
    programs_.prepare(kColorMatrixKey, extendedBuilder("color matrix composite", kCompositeColorMatrixShader, kColorOperationShader), pending);
    programs_.prepare(kGradientKey, extendedBuilder("gradient composite", kCompositeGradientShader, nullptr), pending);
    programs_.prepare(kMaskKey, extendedBuilder("masked composite", kCompositeMaskShader, nullptr), pending);
    for (uint32_t kind = 0; kind < 4; ++kind) {
        programs_.prepare(kSDFEffectKey + kind, sdfEffectBuilder(kind), pending);
    }
}

GLuint CompositePrograms::sampler(ContentFilter minification, ContentFilter magnification, bool mipmapped) {
    const bool trilinear = mipmapped && minification == ContentFilter::Trilinear;
    const size_t index = (minification == ContentFilter::Nearest ? 1 : 0) + (magnification == ContentFilter::Nearest ? 2 : 0) +
        (trilinear ? 4 : 0);
    GLuint &sampler = samplers_[index];
    if (!sampler) {
        glGenSamplers(1, &sampler);
        glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        // A linear or nearest minification reads level 0.
        applyFilter(sampler, minification, magnification, trilinear);
        glSamplerParameterf(sampler, GL_TEXTURE_MAX_LOD, trilinear ? 32.0f : 0.0f);
    }
    return sampler;
}

GLuint CompositePrograms::gaussianSampler() {
    if (!gaussianSampler_) {
        glGenSamplers(1, &gaussianSampler_);
        glSamplerParameteri(gaussianSampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(gaussianSampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(gaussianSampler_, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glSamplerParameteri(gaussianSampler_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        if (device_.capabilities().anisotropicFiltering) {
            glSamplerParameterf(gaussianSampler_, GL_TEXTURE_MAX_ANISOTROPY_EXT, 8.0f);
        }
    }
    return gaussianSampler_;
}

GLuint CompositePrograms::repeatingSampler() {
    if (!repeatingSampler_) {
        glGenSamplers(1, &repeatingSampler_);
        glSamplerParameteri(repeatingSampler_, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glSamplerParameteri(repeatingSampler_, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glSamplerParameteri(repeatingSampler_, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glSamplerParameteri(repeatingSampler_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glSamplerParameterf(repeatingSampler_, GL_TEXTURE_MAX_LOD, 0.0f);
    }
    return repeatingSampler_;
}

GLuint CompositePrograms::transparentTexture() {
    if (!transparent_) {
        // WebGL initializes texture contents to zero: transparent black.
        Texture::Descriptor descriptor;
        descriptor.width = 1;
        descriptor.height = 1;
        descriptor.format = TextureFormat::RGBA8;
        descriptor.usage = kTextureUsageSampled;
        transparent_ = Texture::create(descriptor);
    }
    return transparent_ ? transparent_->texture() : 0;
}

GLuint CompositePrograms::gradientNoiseTexture() {
    if (!gradientNoise_) {
        using rendering::kGradientNoiseWidth;
        Texture::Descriptor descriptor;
        descriptor.width = kGradientNoiseWidth;
        descriptor.height = kGradientNoiseWidth;
        descriptor.format = TextureFormat::RGBA8;
        descriptor.usage = kTextureUsageSampled | kTextureUsageCopyDestination;
        gradientNoise_ = Texture::create(descriptor);
        if (!gradientNoise_) {
            return 0;
        }
        const auto &noise = rendering::gradientNoiseTexels();
        gradientNoise_->uploadBGRA8(0, 0, kGradientNoiseWidth, kGradientNoiseWidth, noise.data());
    }
    return gradientNoise_->texture();
}

void pointCompositeInstances(StateCache &state, GLuint buffer, uint64_t offset) {
    state.bindArrayBuffer(buffer);
    constexpr GLsizei stride = sizeof(CompositeInstanceData);
    const auto at = [offset](size_t field) {
        return reinterpret_cast<const void *>(static_cast<uintptr_t>(offset + field));
    };
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, stride, at(offsetof(CompositeInstanceData, atlasRect)));
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, at(offsetof(CompositeInstanceData, sampleRect)));
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, at(offsetof(CompositeInstanceData, positionRect)));
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, at(offsetof(CompositeInstanceData, pieceRect)));
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, stride, at(offsetof(CompositeInstanceData, pixelMap)));
    glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, stride, at(offsetof(CompositeInstanceData, edgeCoverage)));
    glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, stride, at(offsetof(CompositeInstanceData, tint)));
    glVertexAttribPointer(7, 2, GL_FLOAT, GL_FALSE, stride, at(offsetof(CompositeInstanceData, localSize)));
    glVertexAttribPointer(8, 1, GL_FLOAT, GL_FALSE, stride, at(offsetof(CompositeInstanceData, opacity)));
    glVertexAttribIPointer(9, 1, GL_UNSIGNED_INT, stride, at(offsetof(CompositeInstanceData, clipOffset)));
    glVertexAttribIPointer(10, 1, GL_UNSIGNED_INT, stride, at(offsetof(CompositeInstanceData, clipCount)));
}

// MARK: - Runs

PreparedCompositeRun prepareCompositeRun(
    const rendering::CompositeRun &run,
    std::span<const rendering::CompositeBatch> batches,
    TextureFormat format,
    CompositePrograms &programs,
    UploadArena &uploads,
    UploadArena &indices,
    ClipTable &clipTable
) {
    PreparedCompositeRun prepared;
    const double renderScale = run.renderScale;
    const Point translation = run.translation;
    const double originX = run.surfaceOriginX;
    const double originY = run.surfaceOriginY;
    const DeviceCapabilities &capabilities = programs.device().capabilities();
    const uint64_t uniformAlignment = capabilities.uniformBufferOffsetAlignment;

    /// A texture bound to a unit for one batch, with its sampler.
    struct Binding {
        uint32_t unit = 0;
        rendering::SurfaceRef surface;
        GLuint texture = 0;
        GLuint sampler = 0;
    };
    /// A uniform block range bound for one batch.
    struct Block {
        uint32_t binding = 0;
        UploadAllocation data;
    };
    // One instanced draw per batch the backend draws.
    struct BatchDraw {
        Program *program = nullptr;
        BlendState blend;
        std::vector<Binding> textures;
        std::vector<Block> blocks;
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
        std::vector<BatchDraw> batches;
        uint32_t scissorWidth = 0;
        uint32_t scissorHeight = 0;
        CompositePrograms *programs = nullptr;
        GLuint clipTexture = 0;
        ClipTable *clipTable = nullptr;
    };
    if (run.scissorWidth == 0 || run.scissorHeight == 0) {
        prepared.draw = [](StateCache &, const DrawTarget &) {};
        return prepared;
    }
    auto draw = std::make_shared<RunDraw>();
    draw->scissorWidth = run.scissorWidth;
    draw->scissorHeight = run.scissorHeight;
    draw->programs = &programs;
    draw->clipTable = &clipTable;
    // A group surface's run carries coordinates in the destination's pixel space; clip space is computed
    // directly against the surface's extent at minus its origin, as WebGPU does.
    const bool groupSurface = originX != 0 || originY != 0 ||
        run.targetPixelSize.width != static_cast<double>(run.scissorWidth) ||
        run.targetPixelSize.height != static_cast<double>(run.scissorHeight);
    const Size clipTargetSize = groupSurface
        ? Size{static_cast<double>(run.scissorWidth), static_cast<double>(run.scissorHeight)}
        : run.targetPixelSize;
    const bool blendable = supportsBlending(format, capabilities);

    std::vector<CompositeInstanceData> instances;
    std::vector<RoundedClipData> clips;
    const uint32_t clipBase = clipTable.count();
    for (const rendering::CompositeBatch &batch : batches) {
        const rendering::CompositeBatchKey &key = batch.key;
        const rendering::ShadowDraw *shadow = key.shadowDraw.get();
        const bool mesh = shadow && shadow->drawsMesh();
        Program *program = nullptr;
        // An SDF effect draws one program per operation, made below.
        const rendering::SDFEffectDraw *effect = key.sdfEffectDraw.get();
        std::vector<BatchDraw> effectDraws;
        if (effect) {
            if (!effect->encoded && effect->draws) {
                effect->encoded = std::make_shared<std::vector<SDFEffectOperationData>>(sdfEffectOperations(*effect->draws));
            }
            const auto *operations = static_cast<const std::vector<SDFEffectOperationData> *>(effect->encoded.get());
            for (size_t index = 0; operations && index < operations->size(); ++index) {
                BatchDraw operationDraw;
                operationDraw.program = programs.sdfEffectProgram((*operations)[index].kind);
                if (!operationDraw.program) {
                    effectDraws.clear();
                    break;
                }
                effectDraws.push_back(std::move(operationDraw));
            }
            program = effectDraws.empty() ? nullptr : effectDraws.front().program;
        } else {
            program = shadow                ? programs.shadowProgram(mesh)
                : key.colorMatrixDraw       ? programs.colorMatrixProgram()
                : key.gradientDraw          ? programs.gradientProgram()
                : key.maskDraw              ? programs.maskedProgram()
                : key.opaque                ? programs.program(CompositeVariant::Plain, key.solid)
                                            : programs.program(key.variant, key.solid);
        }
        // An opaque batch is a plain source-over draw without blending; every other batch blends, which the
        // target's format must allow.
        if (!key.opaque && !blendable) {
            program = nullptr;
        }
        // The sampled surface: the entry's (a shadow's lookup or path mask), or the placeholder a solid fill
        // and an analytic shadow bind.
        rendering::SurfaceRef source;
        GLuint sourceTexture = 0;
        if (key.solid || !key.texture) {
            sourceTexture = programs.transparentTexture();
        } else if (Texture *texture = webgl::texture(batch.items.front().content->surface)) {
            source = batch.items.front().content->surface;
            sourceTexture = texture->texture();
            prepared.reads.push_back(source);
        }
        if (!program || sourceTexture == 0) {
            ++prepared.unsupportedBatches;
            continue;
        }
        BatchDraw batchDraw;
        batchDraw.program = program;
        batchDraw.blend = key.opaque ? BlendState::disabled() : compositeBlend(key.compositingMode);
        batchDraw.firstInstance = static_cast<uint32_t>(instances.size());
        const GLuint sampler = programs.sampler(key.minificationFilter, key.magnificationFilter, key.mipmapped);
        batchDraw.textures.push_back({kSourceUnit, source, sourceTexture, sampler});
        if (effect) {
            const auto &operations = *static_cast<const std::vector<SDFEffectOperationData> *>(effect->encoded.get());
            const auto &content = *batch.items.front().content;
            const Size inputSize = content.sdfEffect ? content.sdfEffect->inputPixelSize : Size{};
            const std::array<float, 4> inputPixelSize = {static_cast<float>(inputSize.width), static_cast<float>(inputSize.height), 0, 0};
            const UploadAllocation sizeData = uploads.allocate(sizeof(inputPixelSize), uniformAlignment);
            bool encoded = static_cast<bool>(sizeData);
            if (sizeData) {
                std::memcpy(sizeData.bytes, inputPixelSize.data(), sizeof(inputPixelSize));
            }
            const GLuint nearest = programs.sampler(ContentFilter::Nearest, ContentFilter::Nearest, false);
            for (size_t index = 0; encoded && index < effectDraws.size(); ++index) {
                const SDFEffectOperationData &operation = operations[index];
                const UploadAllocation uniformData = uploads.allocate(alignUp(operation.uniforms.size(), 16), uniformAlignment);
                if (!uniformData) {
                    encoded = false;
                    break;
                }
                std::memset(uniformData.bytes, 0, uniformData.size);
                std::memcpy(uniformData.bytes, operation.uniforms.data(), operation.uniforms.size());
                effectDraws[index].blend = batchDraw.blend;
                effectDraws[index].textures.push_back({kSourceUnit, source, sourceTexture, nearest});
                effectDraws[index].blocks.push_back({kParameterBinding, uniformData});
                effectDraws[index].blocks.push_back({kInputSizeBinding, sizeData});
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
            static_assert(sizeof(ColorMatrixDrawParameters) == 96, "std140's layout of ColorMatrixDrawParameters");
            const ColorMatrixDrawParameters parameters{matrix->columns, static_cast<uint32_t>(matrix->operation), {}};
            const UploadAllocation parameterData = uploads.allocate(sizeof(parameters), uniformAlignment);
            if (!parameterData) {
                ++prepared.unsupportedBatches;
                continue;
            }
            std::memcpy(parameterData.bytes, &parameters, sizeof(parameters));
            batchDraw.blocks.push_back({kParameterBinding, parameterData});
        } else if (const auto &gradient = key.gradientDraw) {
            // Gradient fill parameters: coordinate function and dither noise scale.
            struct GradientDrawParameters {
                std::array<float, 4> coordinates;
                uint32_t function;
                float noiseScale;
                std::array<uint32_t, 2> padding;
            };
            static_assert(sizeof(GradientDrawParameters) == 32, "std140's layout of GradientDrawParameters");
            const float step = rendering::gradientNoiseStep(corePixelFormat(format));
            const GLuint noise = programs.gradientNoiseTexture();
            const float noiseScale = noise ? (gradient->noiseAmplitude * step) : 0.0f;
            const GradientDrawParameters parameters{gradient->coordinates, static_cast<uint32_t>(gradient->function), noiseScale, {}};
            const UploadAllocation parameterData = uploads.allocate(sizeof(parameters), uniformAlignment);
            if (!parameterData) {
                ++prepared.unsupportedBatches;
                continue;
            }
            std::memcpy(parameterData.bytes, &parameters, sizeof(parameters));
            const GLuint gradientSampler = gradient->function == rendering::GradientCoordinateFunction::conic
                ? programs.repeatingSampler()
                : programs.sampler(ContentFilter::Linear, ContentFilter::Linear, false);
            batchDraw.textures.front().sampler = gradientSampler;
            batchDraw.textures.push_back({kSecondaryUnit, nullptr, noise ? noise : programs.transparentTexture(),
                programs.device().nearestSampler()});
            batchDraw.blocks.push_back({kParameterBinding, parameterData});
        } else if (const auto &mask = key.maskDraw) {
            // A masked layer's entry: the mask surface and its texture-coordinate map.
            struct LayerMaskParameters {
                std::array<float, 4> transform;
                std::array<float, 4> sampleRect;
                uint32_t inverts;
                std::array<uint32_t, 3> padding;
            };
            static_assert(sizeof(LayerMaskParameters) == 48, "std140's layout of LayerMaskParameters");
            Texture *maskTexture = webgl::texture(mask->surface);
            const UploadAllocation parameterData = uploads.allocate(sizeof(LayerMaskParameters), uniformAlignment);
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
            batchDraw.textures.push_back({kSecondaryUnit, mask->surface, maskTexture->texture(),
                programs.sampler(ContentFilter::Linear, ContentFilter::Linear, false)});
            batchDraw.blocks.push_back({kParameterBinding, parameterData});
        } else if (shadow) {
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
                batchDraw.meshIndices = indices.allocate(shadow->indices.size() * sizeof(uint16_t), 4);
                if (!batchDraw.meshVertices || !batchDraw.meshIndices) {
                    ++prepared.unsupportedBatches;
                    continue;
                }
                std::memcpy(batchDraw.meshVertices.bytes, shadow->vertices.data(), shadow->vertices.size() * sizeof(rendering::ShadowVertex));
                std::memcpy(batchDraw.meshIndices.bytes, shadow->indices.data(), shadow->indices.size() * sizeof(uint16_t));
            }
            const UploadAllocation parameterData = uploads.allocate(sizeof(parameters), uniformAlignment);
            if (!parameterData) {
                ++prepared.unsupportedBatches;
                continue;
            }
            std::memcpy(parameterData.bytes, &parameters, sizeof(parameters));
            GLuint punchout = programs.transparentTexture();
            rendering::SurfaceRef punchoutSurface;
            if (Texture *punchoutSource = webgl::texture(shadow->source)) {
                punchout = punchoutSource->texture();
                punchoutSurface = shadow->source;
                prepared.reads.push_back(shadow->source);
            }
            // WGSL samples the punchout with the content's sampler and the primary image again with the
            // Gaussian sampler.
            batchDraw.textures.push_back({kSecondaryUnit, punchoutSurface, punchout, sampler});
            batchDraw.textures.push_back({kGaussianUnit, source, sourceTexture, programs.gaussianSampler()});
            batchDraw.blocks.push_back({kParameterBinding, parameterData});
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
            data.clipOffset = clipBase + static_cast<uint32_t>(clips.size());
            for (size_t index = 0; index < content.roundedClips.size(); ++index) {
                // Only the clips the instance evaluates (`CompositeInstance::clips`).
                if (index < rendering::kMaxOmittableClips && !(item.instance.clips & (uint32_t{1} << index))) {
                    continue;
                }
                clips.push_back(roundedClipData(content.roundedClips[index]));
            }
            data.clipCount = clipBase + static_cast<uint32_t>(clips.size()) - data.clipOffset;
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
        if (!draw->instances) {
            prepared.unsupportedBatches += static_cast<uint32_t>(draw->batches.size());
            draw->batches.clear();
        } else {
            std::memcpy(draw->instances.bytes, instances.data(), draw->instances.size);
            clipTable.append(clips);
        }
    }

    prepared.draw = [draw](StateCache &state, const DrawTarget &target) {
        if (draw->batches.empty()) {
            return;
        }
        // The run restores the whole target as its scissor, the viewport its extent when smaller than the
        // attachment.
        const uint32_t attachmentWidth = target.texture->width();
        const uint32_t attachmentHeight = target.texture->height();
        const uint32_t width = std::min(draw->scissorWidth, attachmentWidth);
        const uint32_t height = std::min(draw->scissorHeight, attachmentHeight);
        if (width == 0 || height == 0) {
            return;
        }
        state.setScissor(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
        const bool setsViewport = width != attachmentWidth || height != attachmentHeight;
        if (setsViewport) {
            state.setViewport(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
        }
        CompositePrograms &programs = *draw->programs;
        state.bindTexture(kClipUnit, draw->clipTable->texture());
        state.bindSampler(kClipUnit, programs.device().nearestSampler());
        GLuint pointedArray = 0;
        uint64_t pointedOffset = UINT64_MAX;
        for (const BatchDraw &batch : draw->batches) {
            state.useProgram(batch.program->name());
            state.setBlend(batch.blend);
            for (const Binding &binding : batch.textures) {
                if (Texture *texture = webgl::texture(binding.surface)) {
                    texture->bindForSampling(binding.unit);
                } else {
                    state.bindTexture(binding.unit, binding.texture);
                }
                state.bindSampler(binding.unit, binding.sampler);
            }
            for (const Block &block : batch.blocks) {
                state.bindUniformBuffer(
                    block.binding,
                    block.data.buffer,
                    static_cast<GLintptr>(block.data.offset),
                    static_cast<GLsizeiptr>(block.data.size)
                );
            }
            const uint64_t instanceOffset = draw->instances.offset + uint64_t{batch.firstInstance} * sizeof(CompositeInstanceData);
            if (!batch.mesh) {
                state.bindVertexArray(programs.instanceArray());
                if (pointedArray != programs.instanceArray() || pointedOffset != instanceOffset) {
                    pointCompositeInstances(state, draw->instances.buffer, instanceOffset);
                    pointedArray = programs.instanceArray();
                    pointedOffset = instanceOffset;
                }
                glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(batch.instanceCount));
                continue;
            }
            // The mesh's vertices and the instances, scissored to the mesh's bounds within the run's; then the
            // run's scissor again.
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
            state.setScissor(static_cast<GLint>(left), static_cast<GLint>(top), static_cast<GLsizei>(right - left),
                static_cast<GLsizei>(bottom - top));
            state.bindVertexArray(programs.meshArray());
            pointCompositeInstances(state, draw->instances.buffer, instanceOffset);
            pointedArray = programs.meshArray();
            pointedOffset = instanceOffset;
            state.bindArrayBuffer(batch.meshVertices.buffer);
            constexpr GLsizei stride = sizeof(rendering::ShadowVertex);
            for (GLuint attribute = 0; attribute < 3; ++attribute) {
                glVertexAttribPointer(11 + attribute, 2, GL_FLOAT, GL_FALSE, stride,
                    reinterpret_cast<const void *>(static_cast<uintptr_t>(batch.meshVertices.offset + attribute * 8)));
            }
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, batch.meshIndices.buffer);
            glDrawElementsInstanced(GL_TRIANGLES, static_cast<GLsizei>(batch.indexCount), GL_UNSIGNED_SHORT,
                reinterpret_cast<const void *>(static_cast<uintptr_t>(batch.meshIndices.offset)), static_cast<GLsizei>(batch.instanceCount));
            state.setScissor(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
        }
        if (setsViewport) {
            state.setViewport(0, 0, static_cast<GLsizei>(attachmentWidth), static_cast<GLsizei>(attachmentHeight));
        }
    };
    return prepared;
}

} // namespace ipr::webgl
