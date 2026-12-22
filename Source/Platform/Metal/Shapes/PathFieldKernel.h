//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Rendering/FrameMetrics.h"
#import <Metal/Metal.h>
#include "Metal/Shaders/ShaderTypes.h"
#include "Metal/ShaderResources.h"
#include "Metal/TaskRecorder.h"
#include <memory>

namespace ipr::metal {

// Encodes PathField.metal using its fixed 16 x 16 threadgroup shape.
class PathFieldKernel {
public:
    explicit PathFieldKernel(const std::shared_ptr<ShaderResources> &resources);
    id<MTLDevice> device() const { return device_; }
    id<MTLComputePipelineState> pipelineState() const { return pipelineState_; }
    bool encode(id<MTLBuffer> segments, ipr::shader::PathFieldParams params, id<MTLTexture> texture, id<MTLCommandBuffer> commandBuffer, ipr::FrameMetrics *metrics = nullptr) const;
    /// The kernel's dispatch over `params.width` x `params.height` pixels, written at the params'
    /// output origin of `texture`, for an encoder shared with other work; empty when the arguments
    /// are invalid. Everything it binds is captured by value.
    ComputeTaskDraw dispatch(id<MTLBuffer> segments, ipr::shader::PathFieldParams params, id<MTLTexture> texture) const;

private:
    id<MTLDevice> device_ = nil;
    id<MTLComputePipelineState> pipelineState_ = nil;
};

} // namespace ipr::metal
