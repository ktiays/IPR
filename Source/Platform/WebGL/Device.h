//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Diagnostics/Diagnostics.h"
#include "WebGL/GL.h"
#include "WebGL/StateCache.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ipr::webgl {

/// What the context can do, read from its extensions and limits when the device is created
///. Optional extensions the browser offers are
/// enabled; a missing one is reported as a capability, never substituted.
struct DeviceCapabilities {
    /// Rendering into RGBA16F, RG16F, RGBA32F and R32F (`EXT_color_buffer_float`).
    bool colorBufferFloat = false;
    /// Rendering into RGBA16F only (`EXT_color_buffer_half_float`), where the full extension is absent.
    bool colorBufferHalfFloat = false;
    /// Blending onto 32-bit float targets (`EXT_float_blend`).
    bool float32Blendable = false;
    /// Linear filtering of 32-bit float textures (`OES_texture_float_linear`).
    bool float32Filterable = false;
    /// Non-blocking program completion queries (`KHR_parallel_shader_compile`).
    bool parallelShaderCompile = false;
    /// Anisotropic filtering (`EXT_texture_filter_anisotropic`).
    bool anisotropicFiltering = false;
    uint32_t maxTextureDimension2D = 0;
    uint32_t maxUniformBlockSize = 0;
    uint32_t uniformBufferOffsetAlignment = 256;
    uint32_t maxCombinedTextureImageUnits = 0;
    uint32_t maxVertexAttributes = 0;

    /// Whether a float16 texture can be a render target.
    bool renderableFloat16() const { return colorBufferFloat || colorBufferHalfFloat; }
    /// Whether a float32 texture can be a render target.
    bool renderableFloat32() const { return colorBufferFloat; }

    // The capabilities Core asks for: WebGL 2 is a general-form backend, as WebGPU and Vulkan are.
    bool supportsImageBlocks() const { return false; }
    bool supportsProgrammableBlending() const { return false; }
    bool supportsCornerMaskAttachment() const { return false; }
};

/// How the host asks for its context (`emscripten_webgl_create_context`'s attributes). IPR draws into
/// a frame target of its own and copies it to the canvas once per frame, so the drawing buffer needs no
/// depth, stencil, antialiasing or preservation.
struct ContextOptions {
    /// The canvas's alpha: false when the canvas is opaque over the page.
    bool alpha = true;
    /// Prefer a high-performance GPU on systems with two.
    bool highPerformance = true;
};

/// A WebGL 2 context a renderer executes on. WebGL 1 is not supported: a browser without WebGL 2 gets
/// no device (reported), and the host shows the failure.
///
/// Debug builds check `glGetError` after every pass and upload (`checkErrors`); every error becomes a
/// diagnostic and is counted, and tests fail on any.
class Device {
public:
    /// A device on the canvas `selector` names (`"#canvas"`), or null (reported) when the browser has no
    /// WebGL 2 or the context cannot be created.
    static std::unique_ptr<Device> create(const char *selector, ContextOptions options = {});
    ~Device();
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;

    const DeviceCapabilities &capabilities() const { return capabilities_; }
    /// The renderer and vendor strings, for logs.
    const std::string &adapterDescription() const { return description_; }
    StateCache &state() { return state_; }
    /// Makes the context current on this thread; every GL call of the renderer assumes it is.
    void makeCurrent();
    /// A vertex array object without attributes, for draws whose vertices come from `gl_VertexID`.
    GLuint emptyVertexArray();
    /// The sampler of a texture read with `texelFetch` only: nearest, clamped to its edge.
    GLuint nearestSampler();

    /// Reads and reports every pending GL error, saying where (`occasion`). Returns whether there was
    /// none. Called after each pass in debug builds.
    bool checkErrors(const char *occasion);
    /// GL errors reported since the device was created.
    uint64_t errorCount() const { return errorCount_; }
    bool isLost() const;

    /// Runs the work queued with `addPendingWork` whose condition holds now (program completion,
    /// readback fences). Hosts call it once per turn of their loop.
    void processEvents();
    /// Adds `poll`, called by every `processEvents` until it returns true.
    void addPendingWork(std::function<bool()> poll);
    bool hasPendingWork() const { return !pending_.empty(); }

private:
    Device() = default;
    void readCapabilities();

    intptr_t context_ = 0;
    GLuint emptyVertexArray_ = 0;
    GLuint nearestSampler_ = 0;
    DeviceCapabilities capabilities_;
    std::string description_;
    StateCache state_;
    uint64_t errorCount_ = 0;
    std::vector<std::function<bool()>> pending_;
    DiagnosticGate errorGate_;
};

} // namespace ipr::webgl
