//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Diagnostics/Diagnostics.h"
#include "Metal/Contents/ContentRasterizer.h"
#include "Rendering/EncodedContentDraw.h"
#include "Scene/EncodedContent.h"

namespace ipr::metal {

/// The Metal execution of an encoded content (`ipr::EncodedContent`): records the content's render task
/// (`rendering::EncodedContentDraw`) as one render pass whose draw is the client encoder registered for the
/// content on the renderer's device (`ContentEncoder`). The content is never rasterized into an atlas.
class EncodedContent final : public ContentRasterizer {
public:
    explicit EncodedContent(ipr::EncodedContent &content) : content_(content) {}
    ipr::LayerContent &model() const override { return content_; }
    bool render(id<MTLTexture>, CGRect, RenderContext &) override { return false; }
    /// Records the task into the frame `context` encodes: the pass clears `draw.target`, sets the viewport
    /// and scissor to the content's pixels, then runs the encoder. False, with nothing recorded and the
    /// condition reported once, when no encoder is registered for the content on `context`'s device.
    bool encode(const rendering::EncodedContentDraw &draw, RenderContext &context);

private:
    ipr::EncodedContent &content_;
    DiagnosticGate encoderGate_;
};

} // namespace ipr::metal
