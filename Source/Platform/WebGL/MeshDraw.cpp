//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/MeshDraw.h"
#include "WebGL/Filters/BlurPassEncoder.h"
#include "WebGL/ShaderSources.h"
#include <cmath>
#include <cstring>
#include <vector>

namespace ipr::webgl {

namespace {

ProgramCache::Builder meshBuilder() {
    return []() {
        ProgramDescription description;
        description.label = "mesh";
        description.vertex = shaderSource(false, {}, {kCommonShader, kMeshDrawShader});
        description.fragment = shaderSource(true, {}, {kCommonShader, kMeshDrawShader});
        description.samplers = {{"sourceTexture", kSourceUnit}};
        description.blocks = {{"MeshParameters", kParameterBinding}};
        return description;
    };
}

} // namespace

MeshPrograms::MeshPrograms(Device &device) : device_(device) {
    glGenVertexArrays(1, &vertexArray_);
    device_.state().bindVertexArray(vertexArray_);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    device_.state().bindVertexArray(0);
}

MeshPrograms::~MeshPrograms() {
    if (vertexArray_) {
        if (StateCache *state = StateCache::current()) {
            state->forgetVertexArray(vertexArray_);
        }
        glDeleteVertexArrays(1, &vertexArray_);
    }
}

Program *MeshPrograms::program() {
    return programs_.program(0, meshBuilder());
}

void MeshPrograms::prepareAsync(ProgramPreparation &preparation) {
    programs_.prepare(0, meshBuilder(), preparation.pending());
}

bool MeshPrograms::record(
    FrameEncoder &encoder,
    UploadArena &uploads,
    CompositePrograms &samplers,
    const rendering::SurfaceRef &target,
    const rendering::MeshDraw &draw
) {
    const Texture *output = texture(target);
    Program *mesh = output && supportsBlending(output->format(), device_.capabilities()) ? program() : nullptr;
    const auto &triangles = draw.geometry.vertices;
    if (!mesh || !draw.source || !texture(draw.source->surface) || triangles.empty()) {
        return false;
    }
    MeshParameters parameters;
    for (size_t column = 0; column < 4; ++column) {
        for (size_t row = 0; row < 4; ++row) {
            parameters.matrix[column][row] = draw.geometry.matrix[4 * column + row];
        }
    }
    parameters.textureClamp = draw.textureClamp;
    for (size_t index = 0; index < draw.clipPlaneCount; ++index) {
        const auto &plane = draw.clipPlanes[index];
        parameters.clipPlanes[index] = {plane[0], plane[1], plane[2], 0};
    }
    parameters.clipPlaneCount = draw.clipPlaneCount;
    std::vector<MeshVertexData> vertices(triangles.size());
    for (size_t index = 0; index < triangles.size(); ++index) {
        vertices[index].position = triangles[index].position;
        vertices[index].texcoord = triangles[index].texcoord;
    }
    const UploadAllocation parameterData = uploadUniforms(uploads, device_.capabilities(), &parameters, sizeof(parameters));
    const UploadAllocation vertexData = uploads.allocate(vertices.size() * sizeof(MeshVertexData), 16);
    if (!parameterData || !vertexData) {
        return false;
    }
    std::memcpy(vertexData.bytes, vertices.data(), vertices.size() * sizeof(MeshVertexData));

    const GLsizei vertexCount = static_cast<GLsizei>(vertices.size());
    // The clip space covers the draw's pixels, not the pool's padding.
    const GLsizei viewportWidth = static_cast<GLsizei>(std::lround(draw.drawableSize[0]));
    const GLsizei viewportHeight = static_cast<GLsizei>(std::lround(draw.drawableSize[1]));
    const std::array<GLint, 4> scissor = {
        static_cast<GLint>(draw.scissor[0]),
        static_cast<GLint>(draw.scissor[1]),
        static_cast<GLint>(draw.scissor[2] - draw.scissor[0]),
        static_cast<GLint>(draw.scissor[3] - draw.scissor[1]),
    };
    const GLuint sampler = samplers.sampler(draw.minificationFilter, draw.magnificationFilter, false);
    const GLuint vertexArray = vertexArray_;
    const rendering::SurfaceRef source = draw.source->surface;
    const size_t operation = encoder.beginDraw({target, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
    encoder.addDraw(operation, {draw.source->surface}, [mesh, parameterData, vertexData, vertexCount, viewportWidth, viewportHeight, scissor, sampler,
        vertexArray, source](StateCache &state, const DrawTarget &target) {
        state.useProgram(mesh->name());
        // Premultiplied source over, as Metal's mesh pipeline blends.
        state.setBlend(BlendState::factors(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA));
        state.setViewport(0, 0, viewportWidth, viewportHeight);
        state.setScissor(scissor[0], scissor[1], scissor[2], scissor[3]);
        texture(source)->bindForSampling(kSourceUnit);
        state.bindSampler(kSourceUnit, sampler);
        state.bindUniformBuffer(kParameterBinding, parameterData.buffer, static_cast<GLintptr>(parameterData.offset),
            static_cast<GLsizeiptr>(parameterData.size));
        state.bindVertexArray(vertexArray);
        state.bindArrayBuffer(vertexData.buffer);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(MeshVertexData), reinterpret_cast<const void *>(static_cast<uintptr_t>(vertexData.offset)));
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(MeshVertexData),
            reinterpret_cast<const void *>(static_cast<uintptr_t>(vertexData.offset + offsetof(MeshVertexData, texcoord))));
        glDrawArrays(GL_TRIANGLES, 0, vertexCount);
        state.setViewport(0, 0, static_cast<GLsizei>(target.texture->width()), static_cast<GLsizei>(target.texture->height()));
    });
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::webgl
