//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/BackdropCopy.h"
#include "WebGL/Filters/BlurPassEncoder.h"
#include "WebGL/ShaderSources.h"
#include "WebGL/Texture.h"
#include <array>
#include <cstring>
#include <string>

namespace ipr::webgl {

namespace {

constexpr uint32_t kSourceUnit = 0;
constexpr uint32_t kParameterBinding = 0;

struct BackdropCopyVertex {
    std::array<float, 2> position{};
    std::array<float, 2> texcoord{};
};
static_assert(sizeof(BackdropCopyVertex) == 16, "the layout of the backdrop copy's vertex attributes");
static_assert(sizeof(rendering::BackdropCopyVertex) == sizeof(BackdropCopyVertex), "Core's vertex is the shader's");

struct BackdropCopyUniforms {
    std::array<float, 2> targetSize{};
    std::array<float, 2> sourceSize{};
    std::array<std::array<float, 4>, 4> offsets{};
    std::array<float, 4> weights{};
};
static_assert(sizeof(BackdropCopyUniforms) == 96, "std140's layout of BackdropCopyUniforms");

ProgramCache::Builder copyBuilder(rendering::BackdropDownsampleMode mode) {
    const uint32_t value = static_cast<uint32_t>(mode);
    return [value]() {
        const std::string define = "IPR_BACKDROP_DOWNSAMPLE_MODE " + std::to_string(value);
        ProgramDescription description;
        description.label = "backdrop copy " + std::to_string(value);
        description.vertex = shaderSource(false, {define}, {kCommonShader, kBackdropCopyShader});
        description.fragment = shaderSource(true, {define}, {kCommonShader, kBackdropCopyShader});
        description.samplers = {{"source", kSourceUnit}};
        description.blocks = {{"BackdropCopyUniforms", kParameterBinding}};
        return description;
    };
}

} // namespace

BackdropCopyPrograms::BackdropCopyPrograms(Device &device) : device_(device) {
    for (const auto [sampler, filter] : {std::pair{&linear_, GL_LINEAR}, std::pair{&nearest_, GL_NEAREST}}) {
        glGenSamplers(1, sampler);
        glSamplerParameteri(*sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(*sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(*sampler, GL_TEXTURE_MIN_FILTER, filter);
        glSamplerParameteri(*sampler, GL_TEXTURE_MAG_FILTER, filter);
    }
    glGenVertexArrays(1, &vertexArray_);
    device_.state().bindVertexArray(vertexArray_);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    device_.state().bindVertexArray(0);
}

BackdropCopyPrograms::~BackdropCopyPrograms() {
    StateCache *state = StateCache::current();
    for (GLuint *sampler : {&linear_, &nearest_}) {
        if (*sampler) {
            if (state) {
                state->forgetSampler(*sampler);
            }
            glDeleteSamplers(1, sampler);
        }
    }
    if (vertexArray_) {
        if (state) {
            state->forgetVertexArray(vertexArray_);
        }
        glDeleteVertexArrays(1, &vertexArray_);
    }
}

Program *BackdropCopyPrograms::program(rendering::BackdropDownsampleMode mode) {
    return programs_.program(static_cast<uint64_t>(mode), copyBuilder(mode));
}

void BackdropCopyPrograms::prepareAsync(ProgramPreparation &preparation) {
    for (const rendering::BackdropDownsampleMode mode : {
             rendering::BackdropDownsampleMode::None,
             rendering::BackdropDownsampleMode::FourTaps,
             rendering::BackdropDownsampleMode::SixteenTaps,
         }) {
        programs_.prepare(static_cast<uint64_t>(mode), copyBuilder(mode), preparation.pending());
    }
}

bool BackdropCopyPrograms::record(FrameEncoder &encoder, UploadArena &uploads, const rendering::BackdropCopy &copy) {
    const Texture *surface = texture(copy.surface);
    if (copy.form != rendering::BackdropCopyForm::Render || !texture(copy.source) || !surface ||
        !isRenderable(surface->format(), device_.capabilities())) {
        return false;
    }
    Program *pass = program(copy.mode);
    if (!pass) {
        return false;
    }
    UploadAllocation vertexData;
    UploadAllocation uniformData;
    const GLsizei vertexCount = static_cast<GLsizei>(copy.vertices.size());
    if (vertexCount > 0) {
        BackdropCopyUniforms uniforms;
        uniforms.targetSize = copy.targetSize;
        uniforms.sourceSize = copy.sourceSize;
        for (size_t index = 0; index < 4; ++index) {
            uniforms.offsets[index] = {copy.offsets[index][0], copy.offsets[index][1], 0, 0};
        }
        uniforms.weights = copy.weights;
        vertexData = uploads.allocate(copy.vertices.size() * sizeof(BackdropCopyVertex), 4);
        uniformData = uploadUniforms(uploads, device_.capabilities(), &uniforms, sizeof(uniforms));
        if (!vertexData || !uniformData) {
            return false;
        }
        std::memcpy(vertexData.bytes, copy.vertices.data(), copy.vertices.size() * sizeof(BackdropCopyVertex));
    }
    const auto load = copy.updateBounds ? rendering::LoadAction::load : rendering::LoadAction::clear;
    const size_t operation = encoder.beginDraw({copy.surface, load, rendering::StoreAction::store, {0, 0, 0, 0}});
    if (vertexCount > 0) {
        const GLuint sampler = copy.filter == ContentFilter::Linear ? linear_ : nearest_;
        const GLuint vertexArray = vertexArray_;
        const rendering::SurfaceRef source = copy.source;
        encoder.addDraw(operation, {copy.source}, [pass, vertexData, uniformData, vertexCount, sampler, vertexArray, source,
            clip = copy.updateBounds](StateCache &state, const DrawTarget &) {
            if (clip) {
                state.setScissor(clip->x, clip->y, clip->width, clip->height);
            }
            state.useProgram(pass->name());
            state.setBlend(BlendState::disabled());
            texture(source)->bindForSampling(kSourceUnit);
            state.bindSampler(kSourceUnit, sampler);
            state.bindUniformBuffer(kParameterBinding, uniformData.buffer, static_cast<GLintptr>(uniformData.offset),
                static_cast<GLsizeiptr>(uniformData.size));
            state.bindVertexArray(vertexArray);
            state.bindArrayBuffer(vertexData.buffer);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(BackdropCopyVertex), reinterpret_cast<const void *>(static_cast<uintptr_t>(vertexData.offset)));
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(BackdropCopyVertex),
                reinterpret_cast<const void *>(static_cast<uintptr_t>(vertexData.offset + 8)));
            glDrawArrays(GL_TRIANGLES, 0, vertexCount);
        });
    }
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::webgl
