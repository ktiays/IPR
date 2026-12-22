//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/Device.h"
#include "WebGL/Contents/ContentEncoder.h"
#include <emscripten/html5_webgl.h>
#include <algorithm>

namespace ipr::webgl {

namespace {

constexpr const char *kCategory = "WebGL";

const char *errorName(GLenum error) {
    switch (error) {
        case GL_INVALID_ENUM:
            return "GL_INVALID_ENUM";
        case GL_INVALID_VALUE:
            return "GL_INVALID_VALUE";
        case GL_INVALID_OPERATION:
            return "GL_INVALID_OPERATION";
        case GL_INVALID_FRAMEBUFFER_OPERATION:
            return "GL_INVALID_FRAMEBUFFER_OPERATION";
        case GL_OUT_OF_MEMORY:
            return "GL_OUT_OF_MEMORY";
        default:
            return "an unknown GL error";
    }
}

uint32_t integer(GLenum name) {
    GLint value = 0;
    glGetIntegerv(name, &value);
    return value > 0 ? static_cast<uint32_t>(value) : 0;
}

std::string string(GLenum name) {
    const auto *value = reinterpret_cast<const char *>(glGetString(name));
    return value ? value : "";
}

} // namespace

std::unique_ptr<Device> Device::create(const char *selector, ContextOptions options) {
    EmscriptenWebGLContextAttributes attributes;
    emscripten_webgl_init_context_attributes(&attributes);
    attributes.majorVersion = 2;
    attributes.minorVersion = 0;
    attributes.alpha = options.alpha;
    attributes.premultipliedAlpha = true;
    attributes.antialias = false;
    attributes.depth = false;
    attributes.stencil = false;
    attributes.preserveDrawingBuffer = false;
    attributes.powerPreference = options.highPerformance ? EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE : EM_WEBGL_POWER_PREFERENCE_DEFAULT;
    // Extensions are enabled one by one (`readCapabilities`), so the context carries only those it uses.
    attributes.enableExtensionsByDefault = false;
    const EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context = emscripten_webgl_create_context(selector, &attributes);
    if (context <= 0) {
        IPR_REPORT_ERROR(kCategory, "could not create a WebGL 2 context on ", selector, " (", static_cast<int>(context),
            "); the browser has no WebGL 2");
        return nullptr;
    }
    std::unique_ptr<Device> device(new Device());
    device->context_ = context;
    device->makeCurrent();
    device->readCapabilities();
    return device;
}

Device::~Device() {
    unregisterContentEncoders(*this);
    if (emptyVertexArray_) {
        glDeleteVertexArrays(1, &emptyVertexArray_);
    }
    if (nearestSampler_) {
        glDeleteSamplers(1, &nearestSampler_);
    }
    if (StateCache::current() == &state_) {
        StateCache::setCurrent(nullptr);
    }
    if (context_ > 0) {
        emscripten_webgl_destroy_context(static_cast<EMSCRIPTEN_WEBGL_CONTEXT_HANDLE>(context_));
    }
}

void Device::makeCurrent() {
    if (context_ > 0 && emscripten_webgl_get_current_context() != context_) {
        emscripten_webgl_make_context_current(static_cast<EMSCRIPTEN_WEBGL_CONTEXT_HANDLE>(context_));
    }
    StateCache::setCurrent(&state_);
}

GLuint Device::emptyVertexArray() {
    if (!emptyVertexArray_) {
        glGenVertexArrays(1, &emptyVertexArray_);
    }
    return emptyVertexArray_;
}

GLuint Device::nearestSampler() {
    if (!nearestSampler_) {
        glGenSamplers(1, &nearestSampler_);
        glSamplerParameteri(nearestSampler_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glSamplerParameteri(nearestSampler_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glSamplerParameteri(nearestSampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(nearestSampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    return nearestSampler_;
}

void Device::readCapabilities() {
    const auto context = static_cast<EMSCRIPTEN_WEBGL_CONTEXT_HANDLE>(context_);
    const auto enable = [&](const char *extension) {
        return emscripten_webgl_enable_extension(context, extension) != 0;
    };
    capabilities_.colorBufferFloat = enable("EXT_color_buffer_float");
    capabilities_.colorBufferHalfFloat = enable("EXT_color_buffer_half_float");
    capabilities_.float32Blendable = enable("EXT_float_blend");
    capabilities_.float32Filterable = enable("OES_texture_float_linear");
    capabilities_.parallelShaderCompile = enable("KHR_parallel_shader_compile");
    capabilities_.anisotropicFiltering = enable("EXT_texture_filter_anisotropic");
    capabilities_.maxTextureDimension2D = integer(GL_MAX_TEXTURE_SIZE);
    capabilities_.maxUniformBlockSize = integer(GL_MAX_UNIFORM_BLOCK_SIZE);
    capabilities_.uniformBufferOffsetAlignment = std::max<uint32_t>(4, integer(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT));
    capabilities_.maxCombinedTextureImageUnits = integer(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS);
    capabilities_.maxVertexAttributes = integer(GL_MAX_VERTEX_ATTRIBS);
    description_ = string(GL_RENDERER);
    const std::string vendor = string(GL_VENDOR);
    if (!vendor.empty()) {
        description_ += " (" + vendor + ", " + string(GL_VERSION) + ")";
    }
    if (!capabilities_.renderableFloat16()) {
        IPR_REPORT_ERROR(kCategory, "the context cannot render into float16 textures (no EXT_color_buffer_float or ",
            "EXT_color_buffer_half_float); distance fields, glass and high-precision contents fail");
    }
    // Every texture unit the shaders bind must exist.
    if (capabilities_.maxCombinedTextureImageUnits < kTextureUnitCount) {
        IPR_REPORT_ERROR(kCategory, "the context has ", capabilities_.maxCombinedTextureImageUnits, " texture units; IPR binds up to ",
            kTextureUnitCount);
    }
    // Uploads and readbacks are tightly packed rows (an R8 mask's rows are any width).
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    state_.invalidate();
}

bool Device::checkErrors(const char *occasion) {
    bool clean = true;
    for (int count = 0; count < 16; ++count) {
        const GLenum error = glGetError();
        if (error == GL_NO_ERROR) {
            break;
        }
        clean = false;
        ++errorCount_;
        errorGate_.report(DiagnosticLevel::Error, kCategory, diagnostics::message(errorName(error), " (", static_cast<unsigned>(error),
            ") ", occasion));
    }
    return clean;
}

bool Device::isLost() const {
    return context_ > 0 && emscripten_is_webgl_context_lost(static_cast<EMSCRIPTEN_WEBGL_CONTEXT_HANDLE>(context_));
}

void Device::addPendingWork(std::function<bool()> poll) {
    if (poll) {
        pending_.push_back(std::move(poll));
    }
}

void Device::processEvents() {
    if (pending_.empty()) {
        return;
    }
    makeCurrent();
    // A poll may queue more work; it runs on the next call.
    std::vector<std::function<bool()>> pending;
    pending.swap(pending_);
    for (auto &poll : pending) {
        if (!poll()) {
            pending_.push_back(std::move(poll));
        }
    }
}

} // namespace ipr::webgl
