//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/Readback.h"
#include "Diagnostics/Diagnostics.h"
#include <algorithm>

namespace ipr::webgl {

std::optional<TextureContents> readTexture(Device &device, Texture &texture, uint32_t level) {
    const uint32_t texelBytes = bytesPerTexel(texture.format());
    const bool readable = texture.format() == TextureFormat::RGBA8 || texture.format() == TextureFormat::RGBA16Float ||
        texture.format() == TextureFormat::RGBA32Float;
    if (texture.isDefaultFramebuffer() || level >= texture.mipLevelCount() || !readable ||
        !isRenderable(texture.format(), device.capabilities())) {
        IPR_REPORT_ERROR("WebGL", "a texture of format ", static_cast<int>(texture.format()), " cannot be read back at level ", level);
        return std::nullopt;
    }
    TextureContents contents;
    contents.width = std::max(1u, texture.width() >> level);
    contents.height = std::max(1u, texture.height() >> level);
    contents.bytesPerTexel = texelBytes;
    contents.bytes.resize(static_cast<size_t>(contents.width) * contents.height * texelBytes);
    device.state().bindReadFramebuffer(texture.framebuffer(level));
    glReadPixels(0, 0, static_cast<GLsizei>(contents.width), static_cast<GLsizei>(contents.height), uploadFormat(texture.format()),
        uploadType(texture.format()), contents.bytes.data());
    if (!device.checkErrors("reading a texture back")) {
        return std::nullopt;
    }
    return contents;
}

std::optional<TextureContents> readDefaultFramebuffer(Device &device, uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) {
        return std::nullopt;
    }
    const size_t rowBytes = static_cast<size_t>(width) * 4;
    std::vector<uint8_t> bottomUp(rowBytes * height);
    device.state().bindReadFramebuffer(0);
    glReadPixels(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, bottomUp.data());
    if (!device.checkErrors("reading the default framebuffer back")) {
        return std::nullopt;
    }
    TextureContents contents;
    contents.width = width;
    contents.height = height;
    contents.bytesPerTexel = 4;
    contents.bytes.resize(rowBytes * height);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *src = bottomUp.data() + static_cast<size_t>(height - 1 - y) * rowBytes;
        uint8_t *dst = contents.bytes.data() + static_cast<size_t>(y) * rowBytes;
        std::copy_n(src, rowBytes, dst);
    }
    return contents;
}

} // namespace ipr::webgl
