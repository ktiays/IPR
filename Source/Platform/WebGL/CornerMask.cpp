//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/CornerMask.h"
#include "WebGL/Filters/BlurPassEncoder.h"
#include "WebGL/ShaderSources.h"
#include "WebGL/Texture.h"
#include <algorithm>
#include <cstring>
#include <string>

namespace ipr::webgl {

static_assert(sizeof(rendering::CornerMaskVertex) == 24, "the corner mask's vertex layout");

namespace {

constexpr uint32_t kTextureUnit = 0;
constexpr uint32_t kParameterBinding = 0;

/// One saved region as instance attributes: its clip-space bounds in the saved atlas and its texel offset from
/// the destination (WGSL's `SavedRegion`).
struct SavedRegionData {
    std::array<float, 4> clipRect{};
    std::array<int32_t, 2> offset{};
    std::array<int32_t, 2> padding{};
};
static_assert(sizeof(SavedRegionData) == 32, "the layout of the saved regions' instance attributes");

ProgramCache::Builder cornerBuilder(uint32_t kind) {
    return [kind]() {
        const char *variant = kind == 0 ? "IPR_CORNER_SAVE" : (kind == 1 ? "IPR_CORNER_MULTIPLY" : "IPR_CORNER_ADD");
        ProgramDescription description;
        description.label = std::string("corner mask ") + variant;
        description.vertex = shaderSource(false, {variant}, {kCommonShader, kAnalyticImageShader, kCornerMaskShader});
        description.fragment = shaderSource(true, {variant}, {kCommonShader, kAnalyticImageShader, kCornerMaskShader});
        description.samplers = {{"destination", kTextureUnit}, {"saved", kTextureUnit}};
        description.blocks = {{"CornerMaskParameters", kParameterBinding}};
        return description;
    };
}

void deleteArray(GLuint &array) {
    if (array) {
        if (StateCache *state = StateCache::current()) {
            state->forgetVertexArray(array);
        }
        glDeleteVertexArrays(1, &array);
        array = 0;
    }
}

} // namespace

CornerMaskPrograms::CornerMaskPrograms(Device &device) : device_(device) {
    glGenVertexArrays(1, &saveArray_);
    device_.state().bindVertexArray(saveArray_);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribDivisor(0, 1);
    glVertexAttribDivisor(1, 1);
    glGenVertexArrays(1, &restoreArray_);
    device_.state().bindVertexArray(restoreArray_);
    for (GLuint attribute = 0; attribute < 3; ++attribute) {
        glEnableVertexAttribArray(attribute);
    }
    device_.state().bindVertexArray(0);
}

CornerMaskPrograms::~CornerMaskPrograms() {
    deleteArray(saveArray_);
    deleteArray(restoreArray_);
}

Program *CornerMaskPrograms::program(Kind kind) {
    const uint32_t index = static_cast<uint32_t>(kind);
    return programs_.program(index, cornerBuilder(index));
}

bool CornerMaskPrograms::hasPrograms(TextureFormat format) {
    return supportsBlending(format, device_.capabilities()) && program(Kind::save) && program(Kind::multiply) && program(Kind::add);
}

void CornerMaskPrograms::prepareAsync(ProgramPreparation &preparation) {
    for (uint32_t kind = 0; kind < 3; ++kind) {
        programs_.prepare(kind, cornerBuilder(kind), preparation.pending());
    }
}

bool CornerMaskPrograms::recordSave(
    FrameEncoder &encoder,
    UploadArena &uploads,
    const rendering::SurfaceRef &destination,
    const rendering::SurfaceRef &saved,
    const std::vector<rendering::CornerMaskSave> &saves
) {
    const Texture *output = texture(saved);
    Program *saveProgram = output && isRenderable(output->format(), device_.capabilities()) ? program(Kind::save) : nullptr;
    if (!texture(destination) || !saveProgram) {
        return false;
    }
    const uint32_t targetWidth = output->width();
    const uint32_t targetHeight = output->height();
    std::vector<SavedRegionData> regions;
    regions.reserve(saves.size());
    for (const rendering::CornerMaskSave &save : saves) {
        const uint32_t x = std::min(save.atlas[0], targetWidth);
        const uint32_t y = std::min(save.atlas[1], targetHeight);
        const uint32_t width = std::min(save.atlas[2], targetWidth - x);
        const uint32_t height = std::min(save.atlas[3], targetHeight - y);
        if (width == 0 || height == 0) {
            continue;
        }
        const float left = 2.0f * static_cast<float>(x) / static_cast<float>(targetWidth) - 1.0f;
        const float right = 2.0f * static_cast<float>(x + width) / static_cast<float>(targetWidth) - 1.0f;
        const float top = 1.0f - 2.0f * static_cast<float>(y) / static_cast<float>(targetHeight);
        const float bottom = 1.0f - 2.0f * static_cast<float>(y + height) / static_cast<float>(targetHeight);
        regions.push_back({{left, top, right, bottom}, save.offset, {0, 0}});
    }
    const GLsizei instanceCount = static_cast<GLsizei>(regions.size());
    UploadAllocation regionData;
    if (!regions.empty()) {
        regionData = uploads.allocate(regions.size() * sizeof(SavedRegionData), 16);
        if (!regionData) {
            return false;
        }
        std::memcpy(regionData.bytes, regions.data(), regions.size() * sizeof(SavedRegionData));
    }
    const GLuint vertexArray = saveArray_;
    const GLuint nearest = device_.nearestSampler();
    const rendering::SurfaceRef source = destination;
    const size_t operation = encoder.beginDraw({saved, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
    encoder.addDraw(operation, {destination}, [saveProgram, regionData, instanceCount, vertexArray, nearest, source](StateCache &state, const DrawTarget &) {
        if (instanceCount == 0) {
            return;
        }
        state.useProgram(saveProgram->name());
        state.setBlend(BlendState::disabled());
        texture(source)->bindForSampling(kTextureUnit);
        state.bindSampler(kTextureUnit, nearest);
        state.bindVertexArray(vertexArray);
        state.bindArrayBuffer(regionData.buffer);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(SavedRegionData), reinterpret_cast<const void *>(static_cast<uintptr_t>(regionData.offset)));
        glVertexAttribIPointer(1, 2, GL_INT, sizeof(SavedRegionData),
            reinterpret_cast<const void *>(static_cast<uintptr_t>(regionData.offset + offsetof(SavedRegionData, offset))));
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, instanceCount);
    });
    encoder.endDraw(operation);
    return true;
}

bool CornerMaskPrograms::recordRestore(
    FrameEncoder &encoder,
    size_t operation,
    UploadArena &uploads,
    UploadArena &indices,
    const rendering::CornerMaskDraw &draw,
    const rendering::SurfaceRef &saved,
    TextureFormat format
) {
    Program *multiply = supportsBlending(format, device_.capabilities()) ? program(Kind::multiply) : nullptr;
    Program *add = multiply ? program(Kind::add) : nullptr;
    if (!texture(saved) || !multiply || !add || !draw.indices || draw.vertices.empty() || draw.indices->indices.empty()) {
        return false;
    }
    CornerMaskParameters parameters;
    parameters.projection = draw.projection;
    parameters.blend = draw.blend;
    parameters.continuous = draw.continuous ? 1u : 0u;
    parameters.clampsCoordinates = draw.clampsCoordinates ? 1 : 0;
    const auto &indexValues = draw.indices->indices;
    const UploadAllocation parameterData = uploadUniforms(uploads, device_.capabilities(), &parameters, sizeof(parameters));
    const UploadAllocation vertexData = uploads.allocate(draw.vertices.size() * sizeof(rendering::CornerMaskVertex), 4);
    const UploadAllocation indexData = indices.allocate(indexValues.size() * sizeof(uint16_t), 4);
    if (!parameterData || !vertexData || !indexData) {
        return false;
    }
    std::memcpy(vertexData.bytes, draw.vertices.data(), draw.vertices.size() * sizeof(rendering::CornerMaskVertex));
    std::memcpy(indexData.bytes, indexValues.data(), indexValues.size() * sizeof(uint16_t));
    const GLsizei indexCount = static_cast<GLsizei>(indexValues.size());
    const auto scissor = draw.scissor;
    const auto restored = draw.restoredScissor;
    const GLuint vertexArray = restoreArray_;
    const GLuint nearest = device_.nearestSampler();
    const rendering::SurfaceRef savedSurface = saved;
    encoder.addDraw(operation, {saved}, [multiply, add, parameterData, vertexData, indexData, indexCount, scissor, restored, vertexArray, nearest,
        savedSurface](StateCache &state, const DrawTarget &target) {
        const auto clamped = [&](const std::array<uint32_t, 4> &rect) {
            const uint32_t x = std::min(rect[0], target.texture->width());
            const uint32_t y = std::min(rect[1], target.texture->height());
            return std::array<uint32_t, 4>{x, y, std::min(rect[2], target.texture->width() - x), std::min(rect[3], target.texture->height() - y)};
        };
        const auto clip = clamped(scissor);
        if (clip[2] == 0 || clip[3] == 0) {
            return;
        }
        state.setScissor(static_cast<GLint>(clip[0]), static_cast<GLint>(clip[1]), static_cast<GLsizei>(clip[2]), static_cast<GLsizei>(clip[3]));
        texture(savedSurface)->bindForSampling(kTextureUnit);
        state.bindSampler(kTextureUnit, nearest);
        state.bindUniformBuffer(kParameterBinding, parameterData.buffer, static_cast<GLintptr>(parameterData.offset),
            static_cast<GLsizeiptr>(parameterData.size));
        state.bindVertexArray(vertexArray);
        state.bindArrayBuffer(vertexData.buffer);
        constexpr GLsizei stride = sizeof(rendering::CornerMaskVertex);
        for (GLuint attribute = 0; attribute < 3; ++attribute) {
            glVertexAttribPointer(attribute, 2, GL_FLOAT, GL_FALSE, stride,
                reinterpret_cast<const void *>(static_cast<uintptr_t>(vertexData.offset + attribute * 8)));
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indexData.buffer);
        // Two-draw corner restore: first multiply destination by corner coverage alpha, then add saved corners.
        state.useProgram(multiply->name());
        state.setBlend(BlendState::factors(GL_ZERO, GL_SRC_ALPHA, GL_ZERO, GL_SRC_ALPHA));
        glDrawElements(GL_TRIANGLES, indexCount, GL_UNSIGNED_SHORT, reinterpret_cast<const void *>(static_cast<uintptr_t>(indexData.offset)));
        state.useProgram(add->name());
        state.setBlend(BlendState::factors(GL_ONE, GL_ONE, GL_ONE, GL_ONE));
        glDrawElements(GL_TRIANGLES, indexCount, GL_UNSIGNED_SHORT, reinterpret_cast<const void *>(static_cast<uintptr_t>(indexData.offset)));
        const auto whole = clamped(restored);
        state.setScissor(static_cast<GLint>(whole[0]), static_cast<GLint>(whole[1]), static_cast<GLsizei>(whole[2]), static_cast<GLsizei>(whole[3]));
    });
    return true;
}

} // namespace ipr::webgl
