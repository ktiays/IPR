//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Metal/Metal.h>
#include <functional>

namespace ipr::metal {

struct RenderContext;

/// The target of a frame. `render` invokes `draw` synchronously with the drawable of this frame;
/// neither the context nor the callback may be retained after it returns. Encoding completes
/// inside `draw`, but GPU execution finishes later unless the renderer waits for completion: an
/// output that reads the texture back after `render` returns must opt into waiting.
class RenderOutput {
public:
    virtual ~RenderOutput() = default;
    virtual void render(RenderContext &context, const std::function<void(id<MTLTexture>)> &draw) = 0;
    /// Called after the frame is encoded and before its command buffer is committed, so the
    /// output can schedule presentation on the buffer. The default does nothing.
    virtual void schedulePresentation(RenderContext &context, id<MTLCommandBuffer> commandBuffer) {}
};

} // namespace ipr::metal
