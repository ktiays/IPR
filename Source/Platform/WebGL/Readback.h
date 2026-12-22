//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGL/Device.h"
#include "WebGL/Texture.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace ipr::webgl {

/// A level's texels, rows top first and tightly packed, in the texture's own format (RGBA8 for 8-bit
/// textures, half floats for RGBA16F).
struct TextureContents {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bytesPerTexel = 0;
    std::vector<uint8_t> bytes;

    const uint8_t *texel(uint32_t x, uint32_t y) const {
        return bytes.data() + (static_cast<size_t>(y) * width + x) * bytesPerTexel;
    }
};

/// Reads `level` of `texture` with `glReadPixels`, which waits for the GPU: for tests and captures, never on the
/// frame path. Row 0 is the logical top row, as offscreen textures keep it. Null (reported) for the drawing
/// buffer or a format that cannot be read.
std::optional<TextureContents> readTexture(Device &device, Texture &texture, uint32_t level = 0);

/// Reads the canvas's drawing buffer (framebuffer 0) before the current event-loop turn yields, flipping its
/// bottom-up rows so row 0 is the visual top row of the canvas. For tests only.
std::optional<TextureContents> readDefaultFramebuffer(Device &device, uint32_t width, uint32_t height);

} // namespace ipr::webgl
