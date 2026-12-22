//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/Filters/VariableBlur.h"
#include "WebGL/ShaderSources.h"
#include "WebGL/Texture.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

namespace ipr::webgl {

using rendering::SurfaceRef;

namespace {

constexpr uint32_t kChainUnit = 0;
constexpr uint32_t kMaskUnit = 1;
constexpr uint32_t kFillMaskUnit = 2;
constexpr uint32_t kParameterBinding = 0;

struct CopyUniforms {
    InputRegionData inputRegion;
    std::array<float, 2> origin{};
    uint32_t width = 0;
    uint32_t height = 0;
};
static_assert(sizeof(CopyUniforms) == 64, "std140 layout of CopyUniforms");

struct MirrorCopyUniforms {
    InputRegionData inputRegion;
    std::array<float, 2> origin{};
    std::array<float, 2> clampMin{};
    std::array<float, 2> clampMax{};
    uint32_t width = 0;
    uint32_t height = 0;
    int32_t skipsBaseLevel = 0;
    std::array<int32_t, 3> padding{};
};
static_assert(sizeof(MirrorCopyUniforms) == 96, "std140 layout of MirrorCopyUniforms");

struct DownsampleUniforms {
    std::array<float, 2> texel{};
    uint32_t width = 0;
    uint32_t height = 0;
};
static_assert(sizeof(DownsampleUniforms) == 16, "std140 layout of DownsampleUniforms");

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
static_assert(sizeof(DrawUniforms) == 192, "std140 layout of VariableBlurUniforms");

std::shared_ptr<Texture> sharedTexture(const SurfaceRef &surface) {
    return std::shared_ptr<Texture>(surface, texture(surface));
}

ProgramCache::Builder variableBlurBuilder(uint32_t kind) {
    return [kind]() {
        ProgramDescription description;
        if (kind == 0) {
            description.label = "variable blur copy";
            description.vertex = shaderSource(false, {"IPR_VB_COPY"}, {kCommonShader, kSamplingShader, kVariableBlurShader});
            description.fragment = shaderSource(true, {"IPR_VB_COPY"}, {kCommonShader, kSamplingShader, kVariableBlurShader});
            description.samplers = {{"chainInput", kChainUnit}};
            description.blocks = {{"CopyUniforms", kParameterBinding}};
        } else if (kind == 1) {
            description.label = "variable blur mirror copy";
            description.vertex = shaderSource(false, {"IPR_VB_MIRROR_COPY"}, {kCommonShader, kSamplingShader, kVariableBlurShader});
            description.fragment = shaderSource(true, {"IPR_VB_MIRROR_COPY"}, {kCommonShader, kSamplingShader, kVariableBlurShader});
            description.samplers = {{"chainInput", kChainUnit}};
            description.blocks = {{"MirrorCopyUniforms", kParameterBinding}};
        } else if (kind == 2) {
            description.label = "variable blur downsample";
            description.vertex = shaderSource(false, {"IPR_VB_DOWNSAMPLE"}, {kCommonShader, kSamplingShader, kVariableBlurShader});
            description.fragment = shaderSource(true, {"IPR_VB_DOWNSAMPLE"}, {kCommonShader, kSamplingShader, kVariableBlurShader});
            description.samplers = {{"chainInput", kChainUnit}};
            description.blocks = {{"DownsampleUniforms", kParameterBinding}};
        } else {
            description.label = "variable blur";
            description.vertex = shaderSource(false, {}, {kCommonShader, kSamplingShader, kVariableBlurShader});
            description.fragment = shaderSource(true, {}, {kCommonShader, kSamplingShader, kVariableBlurShader});
            description.samplers = {
                {"chain", kChainUnit},
                {"mask", kMaskUnit},
                {"fillMask", kFillMaskUnit},
            };
            description.blocks = {{"VariableBlurUniforms", kParameterBinding}};
        }
        return description;
    };
}

} // namespace

VariableBlurPrograms::VariableBlurPrograms(Device &device) : device_(device) {
    glGenSamplers(1, &linear_);
    glSamplerParameteri(linear_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(linear_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(linear_, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(linear_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glGenSamplers(1, &mipmap_);
    glSamplerParameteri(mipmap_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(mipmap_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(mipmap_, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glSamplerParameteri(mipmap_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
}

VariableBlurPrograms::~VariableBlurPrograms() {
    StateCache *state = StateCache::current();
    for (GLuint *sampler : {&linear_, &mipmap_}) {
        if (*sampler) {
            if (state) {
                state->forgetSampler(*sampler);
            }
            glDeleteSamplers(1, sampler);
        }
    }
}

TextureFormat VariableBlurPrograms::chainFormat(TextureFormat format) {
    switch (format) {
        case TextureFormat::RGBA8:
            return TextureFormat::RGBA8;
        case TextureFormat::RGBA16Float:
            return TextureFormat::RGBA16Float;
        default:
            return TextureFormat::Undefined;
    }
}

Program *VariableBlurPrograms::program(Kind kind) {
    const uint32_t index = static_cast<uint32_t>(kind);
    return programs_.program(index, variableBlurBuilder(index));
}

void VariableBlurPrograms::prepareAsync(ProgramPreparation &preparation) {
    for (uint32_t kind = 0; kind < 4; ++kind) {
        programs_.prepare(kind, variableBlurBuilder(kind), preparation.pending());
    }
}

std::optional<rendering::BackdropChain> VariableBlurPrograms::buildChain(
    BlurContext &context,
    const VariableBlurChainSource &source,
    const rendering::VariableBlurChain &layout,
    TextureFormat destinationFormat,
    std::string &failure
) {
    Texture *input = texture(source.input);
    const TextureFormat format = chainFormat(destinationFormat);
    if (!input || format == TextureFormat::Undefined || !isRenderable(format, context.capabilities)) {
        failure = "variable blur chain format is unavailable";
        return std::nullopt;
    }
    Program *copyProgram = program(source.mirrored ? Kind::mirrorCopy : Kind::copy);
    Program *downsampleProgram = program(Kind::downsample);
    if (!copyProgram || !downsampleProgram) {
        failure = "variable blur programs are unavailable";
        return std::nullopt;
    }
    const uint32_t width = layout.width();
    const uint32_t height = layout.height();
    const int count = layout.count();
    if (width == 0 || height == 0 || count < 1) {
        failure = "the chain holds no texel";
        return std::nullopt;
    }
    const SurfaceRef chain = context.acquireMipmapped(
        width,
        height,
        format,
        TextureUsage::RenderTarget | TextureUsage::ShaderRead
    );
    Texture *chainTexture = texture(chain);
    if (!chainTexture || static_cast<int>(chainTexture->mipLevelCount()) < count) {
        if (chain) {
            context.release(chain);
        }
        failure = "the chain's texture could not be allocated";
        return std::nullopt;
    }
    const std::array<float, 2> origin = {static_cast<float>(-layout.originX), static_cast<float>(-layout.originY)};
    UploadAllocation copyData;
    if (source.mirrored) {
        MirrorCopyUniforms uniforms;
        uniforms.inputRegion = source.region;
        uniforms.origin = origin;
        uniforms.clampMin = source.clampMin;
        uniforms.clampMax = source.clampMax;
        uniforms.width = width;
        uniforms.height = height;
        uniforms.skipsBaseLevel = layout.skipsBaseLevel ? 1 : 0;
        copyData = uploadUniforms(context.uploads, context.capabilities, &uniforms, sizeof(uniforms));
    } else {
        CopyUniforms uniforms;
        uniforms.inputRegion = source.region;
        uniforms.origin = origin;
        uniforms.width = width;
        uniforms.height = height;
        copyData = uploadUniforms(context.uploads, context.capabilities, &uniforms, sizeof(uniforms));
    }
    if (!copyData) {
        context.release(chain);
        failure = "upload memory is exhausted";
        return std::nullopt;
    }

    struct LevelPass {
        uint32_t level = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        UploadAllocation uniforms;
    };
    std::vector<LevelPass> levels;
    for (int level = 1; level < count; ++level) {
        DownsampleUniforms uniforms;
        uniforms.width = width >> level;
        uniforms.height = height >> level;
        if (uniforms.width == 0 || uniforms.height == 0) {
            break;
        }
        uniforms.texel = {
            1.0f / static_cast<float>(uniforms.width),
            1.0f / static_cast<float>(uniforms.height),
        };
        const UploadAllocation data = uploadUniforms(context.uploads, context.capabilities, &uniforms, sizeof(uniforms));
        if (!data) {
            context.release(chain);
            failure = "upload memory is exhausted";
            return std::nullopt;
        }
        levels.push_back({static_cast<uint32_t>(level), uniforms.width, uniforms.height, data});
    }

    const SurfaceRef inputSurface = source.input;
    const SurfaceRef chainSurface = chain;
    const GLuint linear = linear_;
    const GLuint vertexArray = context.device.emptyVertexArray();
    const uint32_t activeLevels = static_cast<uint32_t>(count);
    context.encoder.appendNativeBlit(
        {source.input},
        {chain},
        [copyProgram, downsampleProgram, inputSurface, chainSurface, copyData, levels = std::move(levels), width, height, activeLevels, linear, vertexArray](
            StateCache &state
        ) {
            Texture *target = texture(chainSurface);
            state.setBlend(BlendState::disabled());
            state.setColorMask(true, true, true, true);
            state.setScissorTest(false);
            state.bindVertexArray(vertexArray);
            state.bindSampler(kChainUnit, linear);

            state.useProgram(copyProgram->name());
            texture(inputSurface)->bindForSampling(kChainUnit);
            state.bindUniformBuffer(
                kParameterBinding,
                copyData.buffer,
                static_cast<GLintptr>(copyData.offset),
                static_cast<GLsizeiptr>(copyData.size)
            );
            state.bindDrawFramebuffer(target->framebuffer(0));
            target->recordWrite();
            state.setViewport(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

            if (!levels.empty()) {
                state.useProgram(downsampleProgram->name());
                for (const LevelPass &pass : levels) {
                    target->setSampledLevels(kChainUnit, pass.level - 1, pass.level - 1);
                    state.bindUniformBuffer(
                        kParameterBinding,
                        pass.uniforms.buffer,
                        static_cast<GLintptr>(pass.uniforms.offset),
                        static_cast<GLsizeiptr>(pass.uniforms.size)
                    );
                    state.bindDrawFramebuffer(target->framebuffer(pass.level));
                    target->recordWrite();
                    state.setViewport(0, 0, static_cast<GLsizei>(pass.width), static_cast<GLsizei>(pass.height));
                    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                }
            }
            target->setSampledLevels(kChainUnit, 0, activeLevels - 1);
            state.setScissorTest(true);
        }
    );

    rendering::BackdropChain result;
    result.texture = chain;
    result.sampled = context.surface(Texture::leadingLevels(sharedTexture(chain), activeLevels));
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

SurfaceRef VariableBlurPrograms::draw(
    BlurContext &context,
    const rendering::VariableBlurDraw &draw,
    size_t width,
    size_t height,
    double renderScale,
    std::string &failure
) {
    const TextureFormat format = textureFormat(draw.format, context.capabilities);
    if (format == TextureFormat::Undefined || width == 0 || height == 0 || !isRenderable(format, context.capabilities)) {
        failure = "the variable blur's format or size is invalid";
        return nullptr;
    }
    if (draw.transparent) {
        const SurfaceRef output = context.acquire(
            width,
            height,
            format,
            TextureUsage::RenderTarget | TextureUsage::ShaderRead
        );
        if (output) {
            context.encoder.endDraw(context.encoder.beginDraw({
                output,
                rendering::LoadAction::clear,
                rendering::StoreAction::store,
                {0, 0, 0, 0},
            }));
        }
        return output;
    }
    if (!draw.input || !draw.input->surface) {
        failure = "the variable blur has no input";
        return nullptr;
    }
    Program *drawProgram = program(Kind::draw);
    if (!drawProgram) {
        failure = "variable blur programs are unavailable";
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

    SurfaceRef maskSurface = draw.input->surface;
    SurfaceRef fillMaskSurface = draw.input->surface;
    if (draw.hasMask) {
        uniforms.hasMask = 1;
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
    const UploadAllocation uniformData = uploadUniforms(context.uploads, context.capabilities, &uniforms, sizeof(uniforms));
    const SurfaceRef output = uniformData
        ? context.acquire(width, height, format, TextureUsage::RenderTarget | TextureUsage::ShaderRead)
        : nullptr;
    if (!output) {
        context.release(chain->texture);
        failure = uniformData ? "the output could not be allocated" : "upload memory is exhausted";
        return nullptr;
    }
    const SurfaceRef sampled = chain->sampled;
    const GLuint mipmap = mipmap_;
    const GLuint linear = linear_;
    const GLuint vertexArray = context.device.emptyVertexArray();
    const size_t operation = context.encoder.beginDraw({
        output,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {0, 0, 0, 0},
    });
    context.encoder.addDraw(
        operation,
        {sampled, maskSurface, fillMaskSurface},
        [drawProgram, sampled, maskSurface, fillMaskSurface, uniformData, mipmap, linear, vertexArray](
            StateCache &state,
            const DrawTarget &
        ) {
            state.useProgram(drawProgram->name());
            state.setBlend(BlendState::disabled());
            texture(sampled)->bindForSampling(kChainUnit);
            state.bindSampler(kChainUnit, mipmap);
            texture(maskSurface)->bindForSampling(kMaskUnit);
            state.bindSampler(kMaskUnit, linear);
            texture(fillMaskSurface)->bindForSampling(kFillMaskUnit);
            state.bindSampler(kFillMaskUnit, linear);
            state.bindUniformBuffer(
                kParameterBinding,
                uniformData.buffer,
                static_cast<GLintptr>(uniformData.offset),
                static_cast<GLsizeiptr>(uniformData.size)
            );
            state.bindVertexArray(vertexArray);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
    );
    context.encoder.endDraw(operation);
    context.release(chain->texture);
    return output;
}

} // namespace ipr::webgl
