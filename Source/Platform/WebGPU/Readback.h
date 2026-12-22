//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGPU/Device.h"
#include "WebGPU/Texture.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace ipr::webgpu {

/// The texels of one level of a texture, rows packed without padding.
struct TextureContents {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bytesPerTexel = 0;
    std::vector<uint8_t> bytes;

    const uint8_t *texel(uint32_t x, uint32_t y) const { return bytes.data() + (static_cast<size_t>(y) * width + x) * bytesPerTexel; }
};

using ReadbackCompletion = std::function<void(std::optional<TextureContents> contents)>;

/// Copies `level` of `texture` (created with `CopySrc`) to the host after every submission so far.
/// WebGPU reads back asynchronously (`mapAsync`): `completion` runs inside `Device::processEvents`,
/// with the texels, or empty on failure, which is reported. It serves the tests and the frame digest.
void readTexture(Device &device, const Texture &texture, uint32_t level, ReadbackCompletion completion);

} // namespace ipr::webgpu
