//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGL/Device.h"
#include "WebGL/Texture.h"
#include <cstdint>
#include <memory>

namespace ipr::webgl {

/// Where a renderer's frames go.
class RenderOutput {
public:
    virtual ~RenderOutput() = default;
    /// The texture the next frame draws into; null when none is available, which leaves the redraw pending.
    virtual std::shared_ptr<Texture> acquireTexture() = 0;
    /// Hands the frame to its destination once its commands have run.
    virtual void present() = 0;
};

/// An offscreen output: one texture of a fixed size that every frame draws into, readable afterwards
/// (`readTexture`). Tests and captures use it. Unlike the canvas, it can be sampled, so backdrops read it in
/// place.
class TextureOutput final : public RenderOutput {
public:
    TextureOutput(Device &device, uint32_t width, uint32_t height, TextureFormat format = TextureFormat::RGBA8);
    std::shared_ptr<Texture> acquireTexture() override { return texture_; }
    void present() override {}
    const std::shared_ptr<Texture> &texture() const { return texture_; }

private:
    std::shared_ptr<Texture> texture_;
};

/// The canvas of the device's context: its drawing buffer, framebuffer 0. It is bottom-up, cannot be sampled
/// and is cleared after the browser presents it, so frames are drawn into the renderer's frame target and
/// copied into it with one flipping blit (`FrameBuildBackend::isSampleable` answers false for it). The host
/// sets the canvas's backing size and configures the output to it.
class SurfaceOutput final : public RenderOutput {
public:
    explicit SurfaceOutput(Device &device);
    /// Configures the output for `width` × `height` pixels, the canvas's backing size.
    bool configure(uint32_t width, uint32_t height);
    TextureFormat format() const { return TextureFormat::RGBA8; }
    std::shared_ptr<Texture> acquireTexture() override;
    /// The browser presents the canvas when the task that drew it returns to the event loop.
    void present() override {}

private:
    Device &device_;
    std::shared_ptr<Texture> drawable_;
    DiagnosticGate gate_;
};

} // namespace ipr::webgl
