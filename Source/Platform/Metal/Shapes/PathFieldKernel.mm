//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Shapes/PathFieldKernel.h"
#include "Metal/RenderContext.h"
#include "Metal/Contents/AtlasUpdateBatch.h"

namespace ipr::metal {

PathFieldKernel::PathFieldKernel(const std::shared_ptr<ShaderResources> &resources)
    : device_(resources ? resources->device() : nil), pipelineState_(resources ? resources->computePipeline(ipr::metal::shaderFunction::pathFieldKernel) : nil) {
}

bool PathFieldKernel::encode(
    id<MTLBuffer> segments,
    ipr::shader::PathFieldParams params,
    id<MTLTexture> texture,
    id<MTLCommandBuffer> commandBuffer,
    ipr::FrameMetrics *metrics
) const {
    ComputeTaskDraw draw = dispatch(segments, params, texture);
    if (!draw) {
        return false;
    }
    encodeComputePass(commandBuffer, metrics, {}, {texture}, std::move(draw));
    return true;
}

ComputeTaskDraw PathFieldKernel::dispatch(id<MTLBuffer> segments, ipr::shader::PathFieldParams params, id<MTLTexture> texture) const {
    if (!pipelineState_) {
        reportMissingRasterPipeline("pathFieldKernel");
        return {};
    }
    if (!segments || !texture || params.width == 0 || params.height == 0) {
        return {};
    }
    // The kernel bins per 16 x 16 tile with threadgroup memory, so the threadgroup shape is fixed.
    const MTLSize threadgroupSize = MTLSizeMake(ipr::shader::PathFieldTileSize, ipr::shader::PathFieldTileSize, 1);
    const MTLSize threadgroupCount = MTLSizeMake(
        (params.width + ipr::shader::PathFieldTileSize - 1) / ipr::shader::PathFieldTileSize,
        (params.height + ipr::shader::PathFieldTileSize - 1) / ipr::shader::PathFieldTileSize,
        1
    );
    return [pipeline = pipelineState_, texture, params, segments, threadgroupCount, threadgroupSize](id<MTLComputeCommandEncoder> encoder) {
        [encoder setComputePipelineState:pipeline];
        [encoder setTexture:texture atIndex:0];
        [encoder setBytes:&params length:sizeof(params) atIndex:0];
        [encoder setBuffer:segments offset:0 atIndex:1];
        [encoder dispatchThreadgroups:threadgroupCount threadsPerThreadgroup:threadgroupSize];
    };
}

} // namespace ipr::metal
