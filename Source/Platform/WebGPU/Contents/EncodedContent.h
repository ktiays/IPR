//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Diagnostics/Diagnostics.h"
#include "Rendering/EncodedContentDraw.h"
#include "Scene/EncodedContent.h"
#include "WebGPU/Contents/ContentRasterizer.h"
#include "WebGPU/FrameEncoder.h"
#include "WebGPU/UploadArena.h"

namespace ipr::webgpu {

/// The WebGPU execution of an encoded content (`ipr::EncodedContent`), as Metal's `metal::EncodedContent`:
/// records the content's render task (`rendering::EncodedContentDraw`) as one draw operation whose native
/// draw is the client encoder registered for the content on the renderer's device (`ContentEncoder`).
class EncodedContent final : public ContentRasterizer {
public:
    explicit EncodedContent(ipr::EncodedContent &content) : content_(content) {}
    LayerContent &model() const override { return content_; }
    /// Records the task into `encoder`: the parameter block copied into `parameters` (a uniform arena the
    /// renderer flushes before it submits; offsets aligned to `uniformAlignment`), then the pass that clears
    /// `draw.target`, sets the viewport and scissor to the content's pixels and runs the encoder registered
    /// on `device`. False, with nothing recorded and the condition reported once, without a registered
    /// encoder or parameter memory.
    bool encode(
        const rendering::EncodedContentDraw &draw,
        FrameEncoder &encoder,
        UploadArena &parameters,
        uint32_t uniformAlignment,
        WGPUDevice device
    );

private:
    ipr::EncodedContent &content_;
    DiagnosticGate encoderGate_;
};

} // namespace ipr::webgpu
