//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/Contents/EncodedContent.h"
#include "WebGL/Contents/ContentEncoder.h"
#include "WebGL/Texture.h"
#include <algorithm>
#include <cstring>

namespace ipr::webgl {

bool EncodedContent::encode(
    const rendering::EncodedContentDraw &draw,
    FrameEncoder &encoder,
    UploadArena &parameters,
    uint32_t uniformAlignment,
    Device &device
) {
    const std::shared_ptr<const ContentEncoder> registered = webgl::contentEncoder(device, content_.encoder());
    if (!registered) {
        encoderGate_.report(
            DiagnosticLevel::Error,
            "EncodedContent",
            diagnostics::message(
                "no content encoder is registered as \"",
                content_.encoder(),
                "\" on the renderer's device; content not drawn"
            )
        );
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
    const size_t operation = encoder.beginDraw(
        {draw.target, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 0, 0, 0}}
    );
    static const EncodedContentParameters kNoParameters;
    ContentEncoderArguments values;
    values.width = draw.width;
    values.height = draw.height;
    values.format = target->format();
    values.internalFormat = internalFormat(target->format());
    values.parametersRevision = draw.parametersRevision;
    values.parameterBuffer = parameterCopy.buffer;
    values.parameterOffset = parameterCopy.offset;
    values.parameterSize = parameterCopy.size;
    encoder.addDraw(operation, {}, [registered, block = draw.parameters, values](StateCache &state, const DrawTarget &drawTarget) {
        const GLuint framebuffer = drawTarget.texture->framebuffer(0);
        state.bindDrawFramebuffer(framebuffer);
        state.setViewport(0, 0, static_cast<GLsizei>(values.width), static_cast<GLsizei>(values.height));
        state.setScissorTest(true);
        state.setScissor(0, 0, static_cast<GLsizei>(values.width), static_cast<GLsizei>(values.height));
        ContentEncoderArguments arguments = values;
        arguments.framebuffer = framebuffer;
        arguments.parameters = block ? block.get() : &kNoParameters;
        registered->encode(arguments);
        // External GL calls bypass the state cache: invalidate every cached binding and restore the pass's target.
        state.invalidate();
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        const GLsizei attachmentWidth = static_cast<GLsizei>(drawTarget.texture->width());
        const GLsizei attachmentHeight = static_cast<GLsizei>(drawTarget.texture->height());
        state.bindDrawFramebuffer(framebuffer);
        state.setViewport(0, 0, attachmentWidth, attachmentHeight);
        state.setScissorTest(true);
        state.setScissor(0, 0, attachmentWidth, attachmentHeight);
        state.setColorMask(true, true, true, true);
    });
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::webgl
