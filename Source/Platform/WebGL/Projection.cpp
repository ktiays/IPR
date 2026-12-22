//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/Projection.h"
#include "WebGL/Filters/BlurPassEncoder.h"
#include "WebGL/ShaderSources.h"
#include <vector>

namespace ipr::webgl {

namespace {

ProgramCache::Builder projectionBuilder() {
    return []() {
        ProgramDescription description;
        description.label = "projection";
        description.vertex = shaderSource(false, {}, {kCommonShader, kRoundedClipCoverageShader, kSamplingShader, kProjectionShader});
        description.fragment = shaderSource(true, {}, {kCommonShader, kRoundedClipCoverageShader, kSamplingShader, kProjectionShader});
        description.samplers = {{"sourceTexture", kSourceUnit}, {"clipData", kClipUnit}};
        description.blocks = {{"ProjectionParameters", kParameterBinding}};
        return description;
    };
}

} // namespace

Program *ProjectionPrograms::program() {
    return programs_.program(0, projectionBuilder());
}

void ProjectionPrograms::prepareAsync(ProgramPreparation &preparation) {
    programs_.prepare(0, projectionBuilder(), preparation.pending());
}

bool ProjectionPrograms::record(
    FrameEncoder &encoder,
    UploadArena &uploads,
    ClipTable &clips,
    CompositePrograms &samplers,
    const rendering::SurfaceRef &target,
    const rendering::ProjectionDraw &draw
) {
    const Texture *output = texture(target);
    Program *projection = output && isRenderable(output->format(), device_.capabilities()) ? program() : nullptr;
    if (!projection || !draw.source || !texture(draw.source->surface)) {
        return false;
    }
    const rendering::RenderContent &source = *draw.source;
    // Every clip of the source, in its own scale.
    std::vector<RoundedClipData> clipData;
    for (const rendering::RoundedClip &clip : source.roundedClips) {
        clipData.push_back(roundedClipData(clip));
    }
    ProjectionParameters parameters;
    parameters.roundedClipCount = static_cast<uint32_t>(clipData.size());
    parameters.clipOffset = clips.append(clipData);
    parameters.inverseX = draw.inverse[0];
    parameters.inverseY = draw.inverse[1];
    parameters.inverseW = draw.inverse[2];
    parameters.sourceFrame = draw.sourceFrame;
    parameters.atlasRect = draw.atlasRect;
    parameters.sampleRect = draw.sampleRect;
    parameters.clipRect = draw.clipRect;
    parameters.drawableSize = draw.drawableSize;
    const UploadAllocation parameterData = uploadUniforms(uploads, device_.capabilities(), &parameters, sizeof(parameters));
    if (!parameterData) {
        return false;
    }
    const GLuint sampler = samplers.sampler(draw.minificationFilter, draw.magnificationFilter, source.mipmapped);
    const GLuint nearest = device_.nearestSampler();
    const GLuint vertexArray = device_.emptyVertexArray();
    const rendering::SurfaceRef sourceSurface = source.surface;
    ClipTable *clipTable = &clips;
    const size_t operation = encoder.beginDraw({target, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
    encoder.addDraw(operation, {source.surface}, [projection, parameterData, sourceSurface, sampler, nearest, vertexArray, clipTable](
        StateCache &state,
        const DrawTarget &
    ) {
        state.useProgram(projection->name());
        state.setBlend(BlendState::disabled());
        texture(sourceSurface)->bindForSampling(kSourceUnit);
        state.bindSampler(kSourceUnit, sampler);
        state.bindTexture(kClipUnit, clipTable->texture());
        state.bindSampler(kClipUnit, nearest);
        state.bindUniformBuffer(kParameterBinding, parameterData.buffer, static_cast<GLintptr>(parameterData.offset),
            static_cast<GLsizeiptr>(parameterData.size));
        state.bindVertexArray(vertexArray);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    });
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::webgl
