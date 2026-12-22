//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGL/GL.h"
#include <array>
#include <cstdint>
#include <vector>

namespace ipr::webgl {

/// Collects root `Texture *` pointers read or written by a pass when declaration auditing is enabled.
struct AuditRecord {
    std::vector<const void *> reads;
    std::vector<const void *> writes;
};

/// The blend of one draw: off, or the equation and factors of WebGPU's `WGPUBlendState`.
struct BlendState {
    bool enabled = false;
    GLenum colorOperation = GL_FUNC_ADD;
    GLenum colorSource = GL_ONE;
    GLenum colorDestination = GL_ZERO;
    GLenum alphaOperation = GL_FUNC_ADD;
    GLenum alphaSource = GL_ONE;
    GLenum alphaDestination = GL_ZERO;

    bool operator==(const BlendState &) const = default;

    static BlendState disabled() { return {}; }
    static BlendState factors(GLenum source, GLenum destination, GLenum alphaSource, GLenum alphaDestination) {
        BlendState state;
        state.enabled = true;
        state.colorSource = source;
        state.colorDestination = destination;
        state.alphaSource = alphaSource;
        state.alphaDestination = alphaDestination;
        return state;
    }
};

/// The texture units the backend binds: every program samples at most this many textures.
constexpr uint32_t kTextureUnitCount = 16;
/// The uniform buffer binding points the backend uses.
constexpr uint32_t kUniformBindingCount = 12;

/// The GL state the backend sets, remembered so a call that would not change it is never made: every GL
/// call is a WebAssembly-to-JavaScript transition in the browser. Everything the backend binds goes through it. `invalidate` forgets every value, after
/// code outside the backend touched the context (an external content encoder). Deleting an object
/// forgets its bindings, as GL unbinds a deleted name.
class StateCache {
public:
    /// The cache of the context current on this thread; null before a device made one current.
    static StateCache *current();
    static void setCurrent(StateCache *cache);

    void useProgram(GLuint program);
    void bindVertexArray(GLuint array);
    void bindDrawFramebuffer(GLuint framebuffer);
    void bindReadFramebuffer(GLuint framebuffer);
    /// Binds `texture` (a `GL_TEXTURE_2D`) to `unit`. Leaves the active texture unit unchanged when `unit`
    /// already holds `texture`; call `activeTexture(unit)` as well before mutating `GL_TEXTURE_2D` state.
    void bindTexture(uint32_t unit, GLuint texture);
    void bindSampler(uint32_t unit, GLuint sampler);
    void bindArrayBuffer(GLuint buffer);
    void bindUniformBuffer(uint32_t index, GLuint buffer, GLintptr offset, GLsizeiptr size);
    void setBlend(const BlendState &blend);
    void setColorMask(bool red, bool green, bool blue, bool alpha);
    void setViewport(GLint x, GLint y, GLsizei width, GLsizei height);
    void setScissor(GLint x, GLint y, GLsizei width, GLsizei height);
    void setScissorTest(bool enabled);
    /// Makes `unit` the active texture unit (for `glTexParameteri` and uploads through it).
    void activeTexture(uint32_t unit);

    void forgetTexture(GLuint texture);
    void forgetFramebuffer(GLuint framebuffer);
    void forgetBuffer(GLuint buffer);
    void forgetProgram(GLuint program);
    void forgetVertexArray(GLuint array);
    void forgetSampler(GLuint sampler);

    /// Forgets every value: the next call of each kind is made.
    void invalidate();
    /// GL calls this cache has suppressed, for frame metrics.
    uint64_t suppressedCalls() const { return suppressed_; }
    void setAudit(AuditRecord *audit) { audit_ = audit; }
    AuditRecord *audit() const { return audit_; }

private:
    static constexpr GLuint kUnknown = 0xffffffffu;
    struct UniformBinding {
        GLuint buffer = kUnknown;
        GLintptr offset = -1;
        GLsizeiptr size = -1;
    };

    GLuint program_ = kUnknown;
    GLuint vertexArray_ = kUnknown;
    GLuint drawFramebuffer_ = kUnknown;
    GLuint readFramebuffer_ = kUnknown;
    GLuint arrayBuffer_ = kUnknown;
    uint32_t activeUnit_ = kUnknown;
    std::array<GLuint, kTextureUnitCount> textures_{};
    std::array<GLuint, kTextureUnitCount> samplers_{};
    std::array<UniformBinding, kUniformBindingCount> uniforms_{};
    BlendState blend_{};
    bool blendEnabledKnown_ = false;
    bool blendFactorsKnown_ = false;
    int colorMask_ = -1;
    std::array<GLint, 4> viewport_{-1, -1, -1, -1};
    std::array<GLint, 4> scissor_{-1, -1, -1, -1};
    int scissorTest_ = -1;
    uint64_t suppressed_ = 0;
    AuditRecord *audit_ = nullptr;
};

} // namespace ipr::webgl
