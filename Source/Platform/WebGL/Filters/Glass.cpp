//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/Filters/Glass.h"
#include "WebGL/Filters/GlassUniforms.h"
#include "WebGL/ShaderSources.h"
#include "WebGL/Texture.h"
#include <cmath>
#include <optional>
#include <string>

namespace ipr::webgl {

using rendering::SurfaceRef;

namespace {

constexpr uint32_t kSourceUnit = 0;
constexpr uint32_t kShapeUnit = 1;
constexpr uint32_t kBackgroundBinding = 0;
constexpr uint32_t kBackgroundDrawBinding = 1;
constexpr uint32_t kForegroundDrawBinding = 0;
constexpr uint32_t kForegroundBinding = 1;

ProgramCache::Builder glassBuilder(uint32_t kind) {
    return [kind]() {
        const bool background = kind == 0 || kind == 1;
        const std::string kindDefine = "IPR_GLASS_KIND " + std::to_string(kind);
        ProgramDescription description;
        description.label = "glass " + std::to_string(kind);
        description.vertex = shaderSource(
            false,
            {kindDefine},
            {kCommonShader, kSamplingShader, kSDFElementShader, kGlassShader}
        );
        description.fragment = shaderSource(
            true,
            {kindDefine},
            {kCommonShader, kSamplingShader, kSDFElementShader, kGlassShader}
        );
        description.samplers = {{"source", kSourceUnit}, {"shape", kShapeUnit}};
        if (background) {
            description.blocks = {
                {"GlassBackgroundParams", kBackgroundBinding},
                {"GlassDrawUniforms", kBackgroundDrawBinding},
            };
        } else {
            description.blocks = {
                {"GlassDrawUniforms", kForegroundDrawBinding},
                {"GlassForegroundParams", kForegroundBinding},
            };
        }
        return description;
    };
}

} // namespace

GlassPrograms::GlassPrograms(Device &device) : device_(device) {
    glGenSamplers(1, &mipmapLinear_);
    glSamplerParameteri(mipmapLinear_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(mipmapLinear_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(mipmapLinear_, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glSamplerParameteri(mipmapLinear_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glGenSamplers(1, &mipmapNearest_);
    glSamplerParameteri(mipmapNearest_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(mipmapNearest_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(mipmapNearest_, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    glSamplerParameteri(mipmapNearest_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
}

GlassPrograms::~GlassPrograms() {
    StateCache *state = StateCache::current();
    for (GLuint *sampler : {&mipmapLinear_, &mipmapNearest_}) {
        if (*sampler) {
            if (state) {
                state->forgetSampler(*sampler);
            }
            glDeleteSamplers(1, sampler);
        }
    }
}

Program *GlassPrograms::program(Kind kind) {
    const uint32_t kindIndex = static_cast<uint32_t>(kind);
    return programs_.program(kindIndex, glassBuilder(kindIndex));
}

void GlassPrograms::prepareAsync(ProgramPreparation &preparation) {
    auto &pending = preparation.pending();
    for (uint32_t kind = 0; kind < 4; ++kind) {
        programs_.prepare(kind, glassBuilder(kind), pending);
    }
}

SurfaceRef GlassPrograms::record(
    BlurContext &context,
    Program *pass,
    const SurfaceRef &source,
    const SurfaceRef &shape,
    const std::vector<std::pair<uint32_t, UploadAllocation>> &blocks,
    size_t width,
    size_t height,
    TextureFormat format
) {
    const SurfaceRef shapeSurface = shape ? shape : source;
    if (!texture(source) || !texture(shapeSurface) || !isRenderable(format, context.capabilities)) {
        return nullptr;
    }
    const SurfaceRef output = context.acquire(
        width,
        height,
        format,
        TextureUsage::RenderTarget | TextureUsage::ShaderRead
    );
    if (!output) {
        return nullptr;
    }
    const GLuint mipmapLinear = mipmapLinear_;
    const GLuint mipmapNearest = mipmapNearest_;
    const GLuint vertexArray = context.device.emptyVertexArray();
    const size_t operation = context.encoder.beginDraw({
        output,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {0, 0, 0, 0},
    });
    context.encoder.addDraw(
        operation,
        {source, shape},
        [pass, source, shapeSurface, blocks, mipmapLinear, mipmapNearest, vertexArray](
            StateCache &state,
            const DrawTarget &
        ) {
            state.useProgram(pass->name());
            state.setBlend(BlendState::disabled());
            texture(source)->bindForSampling(kSourceUnit);
            state.bindSampler(kSourceUnit, mipmapLinear);
            texture(shapeSurface)->bindForSampling(kShapeUnit);
            state.bindSampler(kShapeUnit, mipmapNearest);
            for (const auto &[binding, allocation] : blocks) {
                state.bindUniformBuffer(
                    binding,
                    allocation.buffer,
                    static_cast<GLintptr>(allocation.offset),
                    static_cast<GLsizeiptr>(allocation.size)
                );
            }
            state.bindVertexArray(vertexArray);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
    );
    context.encoder.endDraw(operation);
    return output;
}

SurfaceRef GlassPrograms::drawBackground(
    BlurContext &context,
    VariableBlurPrograms &chains,
    const rendering::GlassBackgroundFilterDraw &draw,
    size_t width,
    size_t height,
    TextureFormat format,
    std::string &failure
) {
    if (!draw.input || !draw.input->surface || width == 0 || height == 0) {
        failure = "the glass background has no input";
        return nullptr;
    }
    if (!isRenderable(format, context.capabilities)) {
        failure = "the glass background's output format is not renderable";
        return nullptr;
    }
    Program *pass = program(draw.sdf ? Kind::backgroundSDF : Kind::background);
    if (!pass) {
        failure = "the glass background's program is missing";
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
    const UploadAllocation params = uploadUniforms(context.uploads, context.capabilities, &paramsData, sizeof(paramsData));
    const UploadAllocation geometry = uploadUniforms(context.uploads, context.capabilities, &drawData, sizeof(drawData));
    SurfaceRef output;
    if (params && geometry) {
        output = record(
            context,
            pass,
            source,
            shape,
            {{kBackgroundBinding, params}, {kBackgroundDrawBinding, geometry}},
            width,
            height,
            format
        );
    }
    if (ownChain) {
        context.release(ownChain->texture);
    }
    if (!output) {
        failure = "the glass background could not be recorded";
    }
    return output;
}

SurfaceRef GlassPrograms::drawForeground(
    BlurContext &context,
    const rendering::GlassForegroundFilterDraw &draw,
    size_t width,
    size_t height,
    TextureFormat format,
    std::string &failure
) {
    if (!draw.input || !draw.input->surface || width == 0 || height == 0) {
        failure = "the glass foreground has no input";
        return nullptr;
    }
    if (!isRenderable(format, context.capabilities)) {
        failure = "the glass foreground's output format is not renderable";
        return nullptr;
    }
    Program *pass = program(draw.sdf ? Kind::foregroundSDF : Kind::foreground);
    if (!pass) {
        failure = "the glass foreground's program is missing";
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
    const UploadAllocation geometry = uploadUniforms(context.uploads, context.capabilities, &drawData, sizeof(drawData));
    const GlassForegroundData &paramsData = draw.params;
    const UploadAllocation params = uploadUniforms(context.uploads, context.capabilities, &paramsData, sizeof(paramsData));
    SurfaceRef output;
    if (geometry && params) {
        output = record(
            context,
            pass,
            draw.input->surface,
            shape,
            {{kForegroundDrawBinding, geometry}, {kForegroundBinding, params}},
            width,
            height,
            format
        );
    }
    if (!output) {
        failure = "the glass foreground could not be recorded";
    }
    return output;
}

} // namespace ipr::webgl
