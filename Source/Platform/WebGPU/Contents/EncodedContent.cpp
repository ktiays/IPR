//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/Contents/EncodedContent.h"
#include "WebGPU/Contents/ContentEncoder.h"
#include "WebGPU/Texture.h"
#include <algorithm>
#include <cstring>

namespace ipr::webgpu {

bool EncodedContent::encode(
    const rendering::EncodedContentDraw &draw,
    FrameEncoder &encoder,
    UploadArena &parameters,
    uint32_t uniformAlignment,
    WGPUDevice device
) {
    const std::shared_ptr<const ContentEncoder> contentEncoder = webgpu::contentEncoder(device, content_.encoder());
    if (!contentEncoder) {
        encoderGate_.report(DiagnosticLevel::Error, "EncodedContent", diagnostics::message(
            "no content encoder is registered as \"", content_.encoder(), "\" on the renderer's device; content not drawn"
        ));
        return false;
    }
    const Texture *target = texture(draw.target);
    if (!target) {
        return false;
    }
    UploadAllocation parameterCopy;
    if (draw.parameters && !draw.parameters->empty()) {
        const uint64_t size = (draw.parameters->size() + 15) / 16 * 16;
        parameterCopy = parameters.allocate(size, std::max<uint32_t>(uniformAlignment, 16));
        if (!parameterCopy) {
            return false;
        }
        std::memset(parameterCopy.bytes, 0, size);
        std::memcpy(parameterCopy.bytes, draw.parameters->data(), draw.parameters->size());
    }
    encoderGate_.reset();
    const size_t operation = encoder.beginDraw({draw.target, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 0, 0, 0}});
    static const EncodedContentParameters kNoParameters;
    ContentEncoderArguments values;
    values.width = draw.width;
    values.height = draw.height;
    values.format = target->format();
    values.parametersRevision = draw.parametersRevision;
    values.parameterBuffer = parameterCopy.buffer;
    values.parameterOffset = parameterCopy.offset;
    values.parameterSize = parameterCopy.size;
    encoder.addDraw(operation, {}, [contentEncoder, block = draw.parameters, values](WGPURenderPassEncoder pass, const DrawTarget &) {
        wgpuRenderPassEncoderSetViewport(pass, 0, 0, static_cast<float>(values.width), static_cast<float>(values.height), 0, 1);
        wgpuRenderPassEncoderSetScissorRect(pass, 0, 0, values.width, values.height);
        ContentEncoderArguments arguments = values;
        arguments.pass = pass;
        arguments.parameters = block ? block.get() : &kNoParameters;
        contentEncoder->encode(arguments);
    });
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::webgpu
