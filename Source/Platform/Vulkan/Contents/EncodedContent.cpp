//
//  Created by ktiays on 2026/11/17.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Contents/EncodedContent.h"
#include "Vulkan/Contents/ContentEncoder.h"
#include "Vulkan/Image.h"
#include <algorithm>
#include <cstring>

namespace ipr::vulkan {

bool EncodedContent::encode(
    const rendering::EncodedContentDraw &draw,
    FrameEncoder &encoder,
    DescriptorArena &descriptors,
    UploadArena &uploads,
    uint32_t offsetAlignment,
    VkDevice device
) {
    const std::shared_ptr<const ContentEncoder> registered =
        vulkan::contentEncoder(device, content_.encoder());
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
    const Image *target = image(draw.target);
    if (!target) {
        return false;
    }
    BufferAllocation parameterCopy;
    if (draw.parameters && !draw.parameters->empty()) {
        const size_t size = (draw.parameters->size() + 15) / 16 * 16;
        parameterCopy = uploads.allocate(size, std::max<uint32_t>(offsetAlignment, 16u));
        if (!parameterCopy) {
            return false;
        }
        std::memset(parameterCopy.mapped, 0, parameterCopy.size);
        std::memcpy(parameterCopy.mapped, draw.parameters->data(), draw.parameters->size());
    }
    encoderGate_.reset();
    const size_t operation = encoder.beginDraw({
        draw.target,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {0, 0, 0, 0},
        draw.width,
        draw.height,
    });
    static const EncodedContentParameters kNoParameters;
    ContentEncoderArguments values;
    values.descriptors = &descriptors;
    values.width = draw.width;
    values.height = draw.height;
    values.format = target->format();
    values.parametersRevision = draw.parametersRevision;
    values.parameterBuffer = parameterCopy.buffer;
    values.parameterOffset = parameterCopy.offset;
    values.parameterSize = parameterCopy.size;
    encoder.addDraw(operation, {}, [registered, block = draw.parameters, values](
        VkCommandBuffer cmd,
        const DrawTarget &drawTarget,
        AuditRecord *
    ) {
        VkViewport viewport{
            0.0f,
            0.0f,
            static_cast<float>(values.width),
            static_cast<float>(values.height),
            0.0f,
            1.0f,
        };
        VkRect2D scissor{{0, 0}, {values.width, values.height}};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        ContentEncoderArguments arguments = values;
        arguments.commandBuffer = cmd;
        arguments.renderPass = drawTarget.renderPass;
        arguments.parameters = block ? block.get() : &kNoParameters;
        registered->encode(arguments);
    });
    encoder.endDraw(operation);
    return true;
}

} // namespace ipr::vulkan
