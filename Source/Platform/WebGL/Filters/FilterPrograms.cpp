//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/Filters/FilterPrograms.h"
#include "WebGL/Filters/BlurPassEncoder.h"
#include "WebGL/ShaderSources.h"
#include "WebGL/Texture.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>

namespace ipr::webgl {

namespace {

constexpr uint32_t kInputUnit = 0;
constexpr uint32_t kSecondaryUnit = 1;
constexpr uint32_t kParameterBinding = 0;

ProgramCache::Builder filterBuilder(uint32_t kind) {
    return [kind]() {
        const std::string kindDefine = "IPR_FILTER_KIND " + std::to_string(kind);
        ProgramDescription description;
        description.label = "filter " + std::to_string(kind);
        description.vertex = shaderSource(false, {kindDefine},
            {kCommonShader, kSamplingShader, kAnalyticImageShader, kColorOperationShader, kFiltersShader});
        description.fragment = shaderSource(true, {kindDefine},
            {kCommonShader, kSamplingShader, kAnalyticImageShader, kColorOperationShader, kFiltersShader});
        description.samplers = {{"inputTexture", kInputUnit}, {"secondaryTexture", kSecondaryUnit}};
        description.blocks = {{"FilterParameters", kParameterBinding}};
        return description;
    };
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

FilterPrograms::FilterPrograms(Device &device) : device_(device) {
    // Clamp-to-edge linear sampling of level 0 (Metal's `sampler(false)`).
    glGenSamplers(1, &sampler_);
    glSamplerParameteri(sampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(sampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(sampler_, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(sampler_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
}

FilterPrograms::~FilterPrograms() {
    if (sampler_) {
        if (StateCache *state = StateCache::current()) {
            state->forgetSampler(sampler_);
        }
        glDeleteSamplers(1, &sampler_);
    }
}

Program *FilterPrograms::program(Kind kind) {
    const uint32_t index = static_cast<uint32_t>(kind);
    return programs_.program(index, filterBuilder(index));
}

bool FilterPrograms::hasProgram(Kind kind, TextureFormat format) {
    return isRenderable(format, device_.capabilities()) && program(kind) != nullptr;
}

void FilterPrograms::prepareAsync(ProgramPreparation &preparation) {
    for (uint32_t index = 0; index < kKindCount; ++index) {
        programs_.prepare(index, filterBuilder(index), preparation.pending());
    }
}

bool FilterPrograms::record(
    Kind kind,
    FrameEncoder &encoder,
    UploadArena &uploads,
    const rendering::SurfaceRef &output,
    const rendering::SurfaceRef &input,
    const rendering::SurfaceRef &secondary,
    std::span<const uint8_t> parameters
) {
    const Texture *target = texture(output);
    Texture *inputTexture = texture(input);
    const rendering::SurfaceRef secondarySurface = secondary ? secondary : input;
    Program *pass = target && isRenderable(target->format(), device_.capabilities()) ? program(kind) : nullptr;
    if (!pass || !inputTexture || !texture(secondarySurface)) {
        return false;
    }
    const UploadAllocation parameterData = uploadUniforms(uploads, device_.capabilities(), parameters.data(), parameters.size());
    if (!parameterData) {
        return false;
    }
    const GLuint sampler = sampler_;
    const GLuint vertexArray = device_.emptyVertexArray();
    const size_t operation = encoder.beginDraw({output, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
    encoder.addDraw(operation, {input, secondary}, [pass, input, secondarySurface, parameterData, sampler, vertexArray](
        StateCache &state,
        const DrawTarget &
    ) {
        state.useProgram(pass->name());
        state.setBlend(BlendState::disabled());
        texture(input)->bindForSampling(kInputUnit);
        state.bindSampler(kInputUnit, sampler);
        texture(secondarySurface)->bindForSampling(kSecondaryUnit);
        state.bindSampler(kSecondaryUnit, sampler);
        state.bindUniformBuffer(kParameterBinding, parameterData.buffer, static_cast<GLintptr>(parameterData.offset),
            static_cast<GLsizeiptr>(parameterData.size));
        state.bindVertexArray(vertexArray);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    });
    encoder.endDraw(operation);
    return true;
}

bool FilterPrograms::recordBatch(
    Kind kind,
    FrameEncoder &encoder,
    UploadArena &uploads,
    const rendering::SurfaceRef &output,
    std::span<const BatchItem> items
) {
    if (items.empty()) {
        return false;
    }
    const Texture *target = texture(output);
    Program *pass = target && isRenderable(target->format(), device_.capabilities()) ? program(kind) : nullptr;
    if (!pass) {
        return false;
    }
    struct PreparedDraw {
        rendering::SurfaceRef input;
        rendering::SurfaceRef secondary;
        UploadAllocation parameters;
        std::array<uint32_t, 4> viewport{};
    };
    const uint32_t targetWidth = target->width();
    const uint32_t targetHeight = target->height();
    std::vector<PreparedDraw> prepared;
    prepared.reserve(items.size());
    std::vector<rendering::SurfaceRef> reads;
    reads.reserve(items.size() * 2);
    for (const BatchItem &item : items) {
        const rendering::SurfaceRef secondary = item.secondary ? item.secondary : item.input;
        if (!texture(item.input) || !texture(secondary)) {
            return false;
        }
        const auto &vp = item.viewport;
        if (vp[2] == 0 || vp[3] == 0 || vp[0] + vp[2] > targetWidth || vp[1] + vp[3] > targetHeight) {
            return false;
        }
        const UploadAllocation parameterData = uploadUniforms(uploads, device_.capabilities(), item.parameters.data(), item.parameters.size());
        if (!parameterData) {
            return false;
        }
        prepared.push_back({item.input, secondary, parameterData, vp});
        reads.push_back(item.input);
        if (item.secondary) {
            reads.push_back(item.secondary);
        }
    }
    const GLuint sampler = sampler_;
    const GLuint vertexArray = device_.emptyVertexArray();
    const size_t operation = encoder.beginDraw({output, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
    encoder.addDraw(operation, reads, [pass, prepared = std::move(prepared), sampler, vertexArray](StateCache &state, const DrawTarget &target) {
        state.useProgram(pass->name());
        state.setBlend(BlendState::disabled());
        state.bindVertexArray(vertexArray);
        for (const PreparedDraw &draw : prepared) {
            texture(draw.input)->bindForSampling(kInputUnit);
            state.bindSampler(kInputUnit, sampler);
            texture(draw.secondary)->bindForSampling(kSecondaryUnit);
            state.bindSampler(kSecondaryUnit, sampler);
            state.bindUniformBuffer(kParameterBinding, draw.parameters.buffer, static_cast<GLintptr>(draw.parameters.offset),
                static_cast<GLsizeiptr>(draw.parameters.size));
            const auto &vp = draw.viewport;
            state.setViewport(static_cast<GLint>(vp[0]), static_cast<GLint>(vp[1]), static_cast<GLsizei>(vp[2]), static_cast<GLsizei>(vp[3]));
            state.setScissor(static_cast<GLint>(vp[0]), static_cast<GLint>(vp[1]), static_cast<GLsizei>(vp[2]), static_cast<GLsizei>(vp[3]));
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        state.setViewport(0, 0, static_cast<GLsizei>(target.texture->width()), static_cast<GLsizei>(target.texture->height()));
        state.setScissor(0, 0, static_cast<GLsizei>(target.texture->width()), static_cast<GLsizei>(target.texture->height()));
    });
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::webgl
