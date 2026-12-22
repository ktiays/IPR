//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Metal/Metal.h>
#include "Scene/EncodedContent.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ipr::metal {

/// What an encoder is handed for one encoded content's render task (`ipr::EncodedContent`).
struct ContentEncoderArguments {
    /// The task's render pass: one colour attachment of `pixelFormat`, cleared to transparent black and
    /// stored, sample count one, no depth or stencil. IPR's own passes also carry an auxiliary attachment
    /// at index 1 (`Metal/AuxiliaryAttachment.h`); this pass does not, so the encoder's pipelines declare
    /// color attachment 0 alone in `pixelFormat`. The viewport and the scissor rectangle cover the
    /// content's `width` × `height` pixels at the attachment's origin; the attachment itself may be larger
    /// (a pooled texture). The encoder sets every pipeline, binding and state it draws with, and does not end
    /// the encoder.
    id<MTLRenderCommandEncoder> encoder = nil;
    uint32_t width = 0;
    uint32_t height = 0;
    MTLPixelFormat pixelFormat = MTLPixelFormatInvalid;
    /// The content's parameter block (`EncodedContent::setParameters`), never null: empty before the
    /// client sets one.
    const EncodedContentParameters *parameters = nullptr;
    uint64_t parametersRevision = 0;
};

/// A client's drawing of encoded contents with Metal: the body that encodes one content's pixels, and the
/// textures it reads. Pipelines, textures and samplers are made on the device the encoder is registered
/// for before it is registered, never while a frame is encoded.
struct ContentEncoder {
    /// Encodes the content's draws. It runs while the frame's command buffer is encoded, on the thread
    /// that renders (a render thread when the renderer uses one), and reads only the arguments and the
    /// resources it owns.
    std::function<void(const ContentEncoderArguments &arguments)> encode;
    /// The textures `encode` binds, beyond the attachment: the task declares them as its reads.
    std::vector<id<MTLTexture>> textures;
};

/// Registers `encoder` as the encoder that draws contents whose `EncodedContent::encoder()` is
/// `identifier` in renderers on `device`, replacing an earlier registration. Any thread; a frame being
/// built keeps the encoder it looked up.
void registerContentEncoder(id<MTLDevice> device, std::string identifier, ContentEncoder encoder);

/// Removes the registration of `identifier` on `device`; contents using it then draw as failed.
void unregisterContentEncoder(id<MTLDevice> device, const std::string &identifier);

/// The encoder registered for `identifier` on `device`, or null.
std::shared_ptr<const ContentEncoder> contentEncoder(id<MTLDevice> device, const std::string &identifier);

} // namespace ipr::metal
