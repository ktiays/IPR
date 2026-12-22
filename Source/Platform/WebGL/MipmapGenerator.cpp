//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/MipmapGenerator.h"
#include "WebGL/ShaderSources.h"
#include <algorithm>

namespace ipr::webgl {

namespace {

constexpr uint32_t kSourceUnit = 0;

ProgramCache::Builder mipmapBuilder() {
    return []() {
        ProgramDescription description;
        description.label = "mipmap";
        description.vertex = shaderSource(false, {}, {kCommonShader, kMipmapShader});
        description.fragment = shaderSource(true, {}, {kCommonShader, kMipmapShader});
        description.samplers = {{"source", kSourceUnit}};
        return description;
    };
}

} // namespace

Program *MipmapGenerator::program() {
    return programs_.program(0, mipmapBuilder());
}

void MipmapGenerator::prepareAsync(ProgramPreparation &preparation) {
    programs_.prepare(0, mipmapBuilder(), preparation.pending());
}

bool MipmapGenerator::encode(StateCache &state, Texture &texture) {
    constexpr uint8_t kRequired = kTextureUsageSampled | kTextureUsageRenderAttachment;
    if (texture.mipLevelCount() < 2 || (texture.usage() & kRequired) != kRequired || !isRenderable(texture.format(), device_.capabilities())) {
        return false;
    }
    Program *levelProgram = program();
    if (!levelProgram) {
        return false;
    }
    state.useProgram(levelProgram->name());
    state.setBlend(BlendState::disabled());
    state.setColorMask(true, true, true, true);
    state.setScissorTest(false);
    state.bindVertexArray(device_.emptyVertexArray());
    state.bindSampler(kSourceUnit, device_.nearestSampler());
    texture.recordWrite();
    for (uint32_t level = 1; level < texture.mipLevelCount(); ++level) {
        const GLsizei width = static_cast<GLsizei>(std::max(1u, texture.width() >> level));
        const GLsizei height = static_cast<GLsizei>(std::max(1u, texture.height() >> level));
        texture.setSampledLevels(kSourceUnit, level - 1, level - 1);
        state.bindDrawFramebuffer(texture.framebuffer(level));
        state.setViewport(0, 0, width, height);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    texture.setSampledLevels(kSourceUnit, 0, texture.mipLevelCount() - 1);
    state.setScissorTest(true);
    return true;
}

} // namespace ipr::webgl
