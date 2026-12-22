//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/StateCache.h"

namespace ipr::webgl {

namespace {

thread_local StateCache *currentCache = nullptr;

} // namespace

StateCache *StateCache::current() {
    return currentCache;
}

void StateCache::setCurrent(StateCache *cache) {
    currentCache = cache;
}

void StateCache::useProgram(GLuint program) {
    if (program_ == program) {
        ++suppressed_;
        return;
    }
    program_ = program;
    glUseProgram(program);
}

void StateCache::bindVertexArray(GLuint array) {
    if (vertexArray_ == array) {
        ++suppressed_;
        return;
    }
    vertexArray_ = array;
    glBindVertexArray(array);
}

void StateCache::bindDrawFramebuffer(GLuint framebuffer) {
    if (drawFramebuffer_ == framebuffer) {
        ++suppressed_;
        return;
    }
    drawFramebuffer_ = framebuffer;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
}

void StateCache::bindReadFramebuffer(GLuint framebuffer) {
    if (readFramebuffer_ == framebuffer) {
        ++suppressed_;
        return;
    }
    readFramebuffer_ = framebuffer;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
}

void StateCache::activeTexture(uint32_t unit) {
    if (activeUnit_ == unit) {
        return;
    }
    activeUnit_ = unit;
    glActiveTexture(GL_TEXTURE0 + unit);
}

void StateCache::bindTexture(uint32_t unit, GLuint texture) {
    if (unit >= kTextureUnitCount) {
        return;
    }
    // Unit state starts unknown: a texture name is never 0xffffffff, and 0 is bound explicitly once.
    if (textures_[unit] == texture + 1) {
        ++suppressed_;
        return;
    }
    textures_[unit] = texture + 1;
    activeTexture(unit);
    glBindTexture(GL_TEXTURE_2D, texture);
}

void StateCache::bindSampler(uint32_t unit, GLuint sampler) {
    if (unit >= kTextureUnitCount) {
        return;
    }
    if (samplers_[unit] == sampler + 1) {
        ++suppressed_;
        return;
    }
    samplers_[unit] = sampler + 1;
    glBindSampler(unit, sampler);
}

void StateCache::bindArrayBuffer(GLuint buffer) {
    if (arrayBuffer_ == buffer) {
        ++suppressed_;
        return;
    }
    arrayBuffer_ = buffer;
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
}

void StateCache::bindUniformBuffer(uint32_t index, GLuint buffer, GLintptr offset, GLsizeiptr size) {
    if (index >= kUniformBindingCount) {
        return;
    }
    UniformBinding &binding = uniforms_[index];
    if (binding.buffer == buffer && binding.offset == offset && binding.size == size) {
        ++suppressed_;
        return;
    }
    binding = {buffer, offset, size};
    glBindBufferRange(GL_UNIFORM_BUFFER, index, buffer, offset, size);
}

void StateCache::setBlend(const BlendState &blend) {
    if (!blend.enabled) {
        if (blendEnabledKnown_ && !blend_.enabled) {
            ++suppressed_;
            return;
        }
        glDisable(GL_BLEND);
        blend_.enabled = false;
        blendEnabledKnown_ = true;
        return;
    }
    if (blendEnabledKnown_ && blendFactorsKnown_ && blend_ == blend) {
        ++suppressed_;
        return;
    }
    if (!blendEnabledKnown_ || !blend_.enabled) {
        glEnable(GL_BLEND);
    }
    const bool equationChanged = !blendFactorsKnown_ || blend_.colorOperation != blend.colorOperation ||
        blend_.alphaOperation != blend.alphaOperation;
    if (equationChanged) {
        glBlendEquationSeparate(blend.colorOperation, blend.alphaOperation);
    }
    const bool factorsChanged = !blendFactorsKnown_ || blend_.colorSource != blend.colorSource ||
        blend_.colorDestination != blend.colorDestination || blend_.alphaSource != blend.alphaSource ||
        blend_.alphaDestination != blend.alphaDestination;
    if (factorsChanged) {
        glBlendFuncSeparate(blend.colorSource, blend.colorDestination, blend.alphaSource, blend.alphaDestination);
    }
    blend_ = blend;
    blendEnabledKnown_ = true;
    blendFactorsKnown_ = true;
}

void StateCache::setColorMask(bool red, bool green, bool blue, bool alpha) {
    const int mask = (red ? 1 : 0) | (green ? 2 : 0) | (blue ? 4 : 0) | (alpha ? 8 : 0);
    if (colorMask_ == mask) {
        ++suppressed_;
        return;
    }
    colorMask_ = mask;
    glColorMask(red, green, blue, alpha);
}

void StateCache::setViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    const std::array<GLint, 4> viewport{x, y, width, height};
    if (viewport_ == viewport) {
        ++suppressed_;
        return;
    }
    viewport_ = viewport;
    glViewport(x, y, width, height);
}

void StateCache::setScissor(GLint x, GLint y, GLsizei width, GLsizei height) {
    const std::array<GLint, 4> scissor{x, y, width, height};
    if (scissor_ == scissor) {
        ++suppressed_;
        return;
    }
    scissor_ = scissor;
    glScissor(x, y, width, height);
}

void StateCache::setScissorTest(bool enabled) {
    const int value = enabled ? 1 : 0;
    if (scissorTest_ == value) {
        ++suppressed_;
        return;
    }
    scissorTest_ = value;
    if (enabled) {
        glEnable(GL_SCISSOR_TEST);
    } else {
        glDisable(GL_SCISSOR_TEST);
    }
}

void StateCache::forgetTexture(GLuint texture) {
    for (GLuint &bound : textures_) {
        if (bound == texture + 1) {
            bound = 1;
        }
    }
}

void StateCache::forgetFramebuffer(GLuint framebuffer) {
    if (drawFramebuffer_ == framebuffer) {
        drawFramebuffer_ = 0;
    }
    if (readFramebuffer_ == framebuffer) {
        readFramebuffer_ = 0;
    }
}

void StateCache::forgetBuffer(GLuint buffer) {
    if (arrayBuffer_ == buffer) {
        arrayBuffer_ = 0;
    }
    for (UniformBinding &binding : uniforms_) {
        if (binding.buffer == buffer) {
            binding = {};
        }
    }
}

void StateCache::forgetProgram(GLuint program) {
    // A deleted program stays in use until another is installed; its name may be reused.
    if (program_ == program) {
        program_ = kUnknown;
    }
}

void StateCache::forgetVertexArray(GLuint array) {
    if (vertexArray_ == array) {
        vertexArray_ = 0;
    }
}

void StateCache::forgetSampler(GLuint sampler) {
    for (GLuint &bound : samplers_) {
        if (bound == sampler + 1) {
            bound = 1;
        }
    }
}

void StateCache::invalidate() {
    program_ = kUnknown;
    vertexArray_ = kUnknown;
    drawFramebuffer_ = kUnknown;
    readFramebuffer_ = kUnknown;
    arrayBuffer_ = kUnknown;
    activeUnit_ = kUnknown;
    textures_.fill(0);
    samplers_.fill(0);
    uniforms_.fill({});
    blendEnabledKnown_ = false;
    blendFactorsKnown_ = false;
    colorMask_ = -1;
    viewport_ = {-1, -1, -1, -1};
    scissor_ = {-1, -1, -1, -1};
    scissorTest_ = -1;
}

} // namespace ipr::webgl
