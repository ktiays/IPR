//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Contents/EncodedContent.h"
#include "Metal/Contents/ContentEncoder.h"
#include "Metal/PixelFormat.h"
#include "Metal/RenderContext.h"

namespace ipr::metal {

bool EncodedContent::encode(const rendering::EncodedContentDraw &draw, RenderContext &context) {
    const std::shared_ptr<const ContentEncoder> encoder = contentEncoder(context.device, content_.encoder());
    if (!encoder) {
        encoderGate_.report(DiagnosticLevel::Error, "EncodedContent", diagnostics::message(
            "no content encoder is registered as \"", content_.encoder(), "\" on the renderer's device; content not drawn"
        ));
        return false;
    }
    id<MTLTexture> target = texture(draw.target);
    if (!target || !context.currentCommandBuffer) {
        return false;
    }
    encoderGate_.reset();
    FrameMetrics *metrics = context.frameMetrics.get();
    MTLRenderPassDescriptor *pass = makeRenderPassDescriptor(metrics);
    pass.colorAttachments[0].texture = target;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    // The client's pipelines declare the content's attachment alone (`ContentEncoderArguments`).
    const RenderPassTask task = beginRenderPass(context.currentCommandBuffer, pass, metrics, RenderPassAttachments::targetOnly);
    TaskInputs inputs;
    for (id<MTLTexture> texture : encoder->textures) {
        inputs.append(texture);
    }
    static const EncodedContentParameters kNoParameters;
    const uint32_t width = draw.width;
    const uint32_t height = draw.height;
    const MTLPixelFormat format = pixelFormat(draw.format);
    const std::shared_ptr<const EncodedContentParameters> parameters = draw.parameters;
    const uint64_t revision = draw.parametersRevision;
    task.drawReading(inputs, [encoder, parameters, revision, width, height, format](id<MTLRenderCommandEncoder> renderEncoder, const TaskPlacement &) {
        [renderEncoder setViewport:(MTLViewport){0, 0, (double)width, (double)height, 0, 1}];
        [renderEncoder setScissorRect:(MTLScissorRect){0, 0, width, height}];
        ContentEncoderArguments arguments;
        arguments.encoder = renderEncoder;
        arguments.width = width;
        arguments.height = height;
        arguments.pixelFormat = format;
        arguments.parameters = parameters ? parameters.get() : &kNoParameters;
        arguments.parametersRevision = revision;
        encoder->encode(arguments);
    });
    task.end();
    return true;
}

} // namespace ipr::metal
