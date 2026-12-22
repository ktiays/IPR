//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/EncodedContent.h"
#include "WebGL/Device.h"
#include "WebGL/PixelFormat.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace ipr::webgl {

/// Arguments handed to a client's WebGL 2 content encoder for one encoded content's render task
/// (`ipr::EncodedContent`).
struct ContentEncoderArguments {
    /// The bound draw framebuffer: one color attachment of `format` (`internalFormat`), cleared to transparent
    /// black, no depth or stencil. Viewport and scissor cover `(0, 0, width, height)` in the offscreen FBO's
    /// top-left convention (the attachment may be larger due to pooling).
    GLuint framebuffer = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    TextureFormat format = TextureFormat::Undefined;
    GLenum internalFormat = 0;
    /// The content's parameter block, never null: empty before the client sets one.
    const EncodedContentParameters *parameters = nullptr;
    uint64_t parametersRevision = 0;
    /// A copy of the parameter block uploaded into a uniform buffer before the frame's commands run, aligned to
    /// the device's `uniformBufferOffsetAlignment` and padded to 16 bytes; 0 when the block is empty.
    GLuint parameterBuffer = 0;
    uint64_t parameterOffset = 0;
    uint64_t parameterSize = 0;
};

/// A client's drawing of encoded contents with WebGL 2. Programs, textures, samplers and buffers are created on
/// the device's context before registration, never while a frame is encoded. The renderer invalidates its GL
/// state cache after `encode` returns so client state mutations do not leak into subsequent IPR passes.
struct ContentEncoder {
    std::function<void(const ContentEncoderArguments &arguments)> encode;
};

/// Registers `encoder` for contents whose `EncodedContent::encoder()` is `identifier` on `device`.
void registerContentEncoder(Device &device, std::string identifier, ContentEncoder encoder);

/// Removes the registration of `identifier` on `device`; contents using it then draw as failed.
void unregisterContentEncoder(Device &device, const std::string &identifier);

/// Removes every registration associated with `device`.
void unregisterContentEncoders(Device &device);

/// The encoder registered for `identifier` on `device`, or null.
std::shared_ptr<const ContentEncoder> contentEncoder(Device &device, const std::string &identifier);

} // namespace ipr::webgl
