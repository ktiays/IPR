//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/EncodedContent.h"
#include <webgpu/webgpu.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace ipr::webgpu {

/// What an encoder is handed for one encoded content's render task (`ipr::EncodedContent`), as Metal's `ContentEncoderArguments`.
struct ContentEncoderArguments {
    /// The task's render pass: one colour attachment of `format`, cleared to transparent black and stored,
    /// sample count one, no depth or stencil. The viewport and the scissor rectangle cover the content's
    /// `width` × `height` pixels at the attachment's origin; the attachment may be larger (a pooled
    /// texture). The encoder sets every pipeline and bind group it draws with and does not end the pass.
    WGPURenderPassEncoder pass = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    WGPUTextureFormat format = WGPUTextureFormat_Undefined;
    /// The content's parameter block, never null: empty before the client sets one.
    const EncodedContentParameters *parameters = nullptr;
    uint64_t parametersRevision = 0;
    /// A copy of the block in a buffer the renderer writes before it submits the frame, bindable as a
    /// uniform or read-only storage buffer at `parameterOffset` (a multiple of the device's uniform offset
    /// alignment) for `parameterSize` bytes (the block's size rounded up to 16): WebGPU has no inline
    /// bytes, Metal's `setFragmentBytes`. Each content of a frame has its own copy, so contents sharing an
    /// encoder do not overwrite each other's values, as one buffer written with `wgpuQueueWriteBuffer`
    /// would. The copy starts at an offset aligned to the device's `minUniformBufferOffsetAlignment`, so a
    /// block that holds several uniform bindings places each at a multiple of that alignment (at most 256)
    /// from its start and binds it at `parameterOffset` plus that offset. Null for an empty block.
    WGPUBuffer parameterBuffer = nullptr;
    uint64_t parameterOffset = 0;
    uint64_t parameterSize = 0;
};

/// A client's drawing of encoded contents with WebGPU: the body that encodes one content's pixels.
/// Pipelines, textures, samplers and buffers are made on the device the encoder is registered for before
/// it is registered, never while a frame is encoded.
struct ContentEncoder {
    /// Encodes the content's draws, on the thread that renders, reading only the arguments and the
    /// resources it owns.
    std::function<void(const ContentEncoderArguments &arguments)> encode;
};

/// Registers `encoder` for contents whose `EncodedContent::encoder()` is `identifier` in renderers on
/// `device`, replacing an earlier registration. Any thread.
void registerContentEncoder(WGPUDevice device, std::string identifier, ContentEncoder encoder);

/// Removes the registration of `identifier` on `device`; contents using it then draw as failed.
void unregisterContentEncoder(WGPUDevice device, const std::string &identifier);

/// The encoder registered for `identifier` on `device`, or null.
std::shared_ptr<const ContentEncoder> contentEncoder(WGPUDevice device, const std::string &identifier);

} // namespace ipr::webgpu
