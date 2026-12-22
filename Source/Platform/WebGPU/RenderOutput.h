//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGPU/Device.h"
#include "WebGPU/Texture.h"
#include <cstdint>
#include <memory>

namespace ipr::webgpu {

/// Where a renderer's frames go.
class RenderOutput {
public:
    virtual ~RenderOutput() = default;
    /// The texture the next frame draws into; null when none is available, which leaves the redraw
    /// pending.
    virtual std::shared_ptr<Texture> acquireTexture() = 0;
    /// Hands the frame to its destination once its commands are submitted.
    virtual void present() = 0;
};

/// An offscreen output: one texture of a fixed size and format that every frame draws into, readable
/// afterwards (`readTexture`). Tests and captures use it.
class TextureOutput final : public RenderOutput {
public:
    TextureOutput(Device &device, uint32_t width, uint32_t height, WGPUTextureFormat format = WGPUTextureFormat_BGRA8Unorm);
    std::shared_ptr<Texture> acquireTexture() override { return texture_; }
    void present() override {}
    const std::shared_ptr<Texture> &texture() const { return texture_; }

private:
    std::shared_ptr<Texture> texture_;
};

/// Configuration options for a `SurfaceOutput`.
struct SurfaceOutputOptions {
    /// Request an opaque swapchain (`WGPUCompositeAlphaMode_Opaque`) when the surface fills the canvas
    /// without blending over page content behind it.
    bool opaque = false;
    /// Request `TextureBinding` and `CopySrc` on the swapchain texture so backdrops or readbacks can
    /// read it directly. Set to false when the renderer always composites into a retained frame target
    /// and only copies into the swapchain (`CopyDst` / `RenderAttachment`).
    bool sampleable = true;
};

/// A `WGPUSurface` the host created: in the browser, the canvas (emdawnwebgpu's
/// `WGPUEmscriptenSurfaceSourceCanvasHTMLSelector`); natively, a window (Dawn's surface sources). The
/// output configures it and draws into its current texture each frame. Creating the surface is the
/// host's, so the renderer holds no window-system code.
class SurfaceOutput final : public RenderOutput {
public:
    /// Takes a reference to `surface`.
    SurfaceOutput(Device &device, WGPUSurface surface);
    ~SurfaceOutput() override;
    /// Configures the surface for `width` × `height` pixels (the canvas's or window's backing size).
    /// The format is the surface's preferred one (`getPreferredCanvasFormat` in the browser:
    /// `bgra8unorm` or `rgba8unorm`). False (reported) when the surface offers no usable format.
    bool configure(uint32_t width, uint32_t height, SurfaceOutputOptions options = {});
    WGPUTextureFormat format() const { return format_; }
    std::shared_ptr<Texture> acquireTexture() override;
    void present() override;

private:
    Device &device_;
    WGPUSurface surface_ = nullptr;
    WGPUTextureFormat format_ = WGPUTextureFormat_Undefined;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    SurfaceOutputOptions options_{};
    bool configured_ = false;
    bool acquired_ = false;
    DiagnosticGate gate_;
};

} // namespace ipr::webgpu
