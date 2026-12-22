//
//  Created by ktiays on 2026/10/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Contents/AtlasUpdateBatch.h"
#include "Rendering/AtlasPolicy.h"
#include "Diagnostics/Diagnostics.h"
#include <algorithm>
#include <mutex>
#include <set>
#include <string>
#include <utility>

namespace ipr::metal {

void reportMissingRasterPipeline(const char *function) {
    // Once per kernel for the process: without its pipeline a content fails every frame.
    static std::mutex mutex;
    static std::set<std::string> reported;
    {
        const std::lock_guard<std::mutex> lock(mutex);
        if (!reported.insert(function).second) {
            return;
        }
    }
    IPR_REPORT_ERROR("Renderer", "the ", function, " pipeline is unavailable; the contents it rasterizes are not drawn");
}

ComputeTaskDraw atlasRegionFill(
    const RenderContext &context,
    id<MTLTexture> texture,
    uint32_t x,
    uint32_t y,
    uint32_t width,
    uint32_t height,
    simd_float4 color
) {
    id<MTLComputePipelineState> pipeline = context.shaderResources ? context.shaderResources->computePipeline(shaderFunction::atlasRegionFillKernel) : nil;
    if (!pipeline) {
        reportMissingRasterPipeline("atlasRegionFillKernel");
        return {};
    }
    if (!texture || width == 0 || height == 0) {
        return {};
    }
    const shader::AtlasRegionFill fill = {x, y, width, height, color};
    const MTLSize threadgroupSize = MTLSizeMake(16, 16, 1);
    const MTLSize threadgroupCount = MTLSizeMake((width + 15) / 16, (height + 15) / 16, 1);
    return [pipeline, texture, fill, threadgroupCount, threadgroupSize](id<MTLComputeCommandEncoder> encoder) {
        [encoder setComputePipelineState:pipeline];
        [encoder setTexture:texture atIndex:0];
        [encoder setBytes:&fill length:sizeof(fill) atIndex:0];
        [encoder dispatchThreadgroups:threadgroupCount threadsPerThreadgroup:threadgroupSize];
    };
}

void AtlasUpdateBatch::add(
    ContentRasterizer &content,
    id<MTLTexture> destination,
    CGRect rect,
    std::optional<ipr::Rect> region,
    RenderContext &context,
    Completion completion
) {
    const RasterStaging staging = content.rasterStaging();
    Item item;
    if (staging == RasterStaging::none) {
        // Written now, as before the batch; its completion runs with the others.
        item.rendered = region ? content.renderRegion(destination, rect, *region, context) : content.render(destination, rect, context);
        item.completion = std::move(completion);
        items_.push_back(std::move(item));
        return;
    }
    item.content = &content;
    item.staging = staging;
    item.destination = destination;
    item.destinationOrigin = MTLOriginMake(static_cast<NSUInteger>(rect.origin.x), static_cast<NSUInteger>(rect.origin.y), 0);
    item.width = static_cast<uint32_t>(rect.size.width);
    item.height = static_cast<uint32_t>(rect.size.height);
    item.region = region;
    item.completion = std::move(completion);
    // A region is rasterized at the slot's size; an empty slot holds nothing.
    const bool regionFits = !region || (region->size.width == item.width && region->size.height == item.height);
    if (!destination || item.width == 0 || item.height == 0 || static_cast<int>(item.width) > maxDimension_ ||
        static_cast<int>(item.height) > maxDimension_ || !regionFits) {
        item.content = nullptr;
    }
    items_.push_back(std::move(item));
}

void AtlasUpdateBatch::encode(RenderContext &context) {
    if (items_.empty()) {
        return;
    }
    std::vector<Item> items = std::move(items_);
    items_.clear();
    std::vector<bool> rasterized(items.size(), false);
    for (size_t index = 0; index < items.size(); ++index) {
        rasterized[index] = items[index].rendered;
    }

    // One staging group per kind and pixel format, in the order of first use.
    struct Group {
        RasterStaging staging;
        MTLPixelFormat format;
        std::vector<size_t> members;
        ipr::rendering::StagingLayout layout;
        std::vector<id<MTLTexture>> textures;
    };
    std::vector<Group> groups;
    std::vector<size_t> groupOfItem(items.size(), SIZE_MAX);
    for (size_t index = 0; index < items.size(); ++index) {
        const Item &item = items[index];
        if (!item.content) {
            continue;
        }
        size_t group = 0;
        while (group < groups.size() && !(groups[group].staging == item.staging && groups[group].format == item.destination.pixelFormat)) {
            ++group;
        }
        if (group == groups.size()) {
            groups.push_back({item.staging, item.destination.pixelFormat, {}, {}, {}});
        }
        groups[group].members.push_back(index);
        groupOfItem[index] = group;
    }
    std::vector<size_t> memberIndex(items.size(), 0);
    for (Group &group : groups) {
        std::vector<ipr::Size> sizes;
        sizes.reserve(group.members.size());
        for (size_t member = 0; member < group.members.size(); ++member) {
            const Item &item = items[group.members[member]];
            sizes.push_back({static_cast<double>(item.width), static_cast<double>(item.height)});
            memberIndex[group.members[member]] = member;
        }
        group.layout = ipr::rendering::layoutStagingRegions(sizes, maxDimension_);
        for (const auto &page : group.layout.pages) {
            group.textures.push_back(group.staging == RasterStaging::compute
                ? context.acquireTemporaryTexture(page.width, page.height, group.format, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite)
                : context.acquireStagingTexture(page.width, page.height, group.format));
        }
    }

    // The rasterizations and their copies are one content rasterization of the frame description.
    TaskRecorder *recorder = currentTaskRecorder();
    const size_t operationGroup = recorder
        ? recorder->beginGroup(ipr::rendering::OperationGroupKind::contentRasterization, nullptr)
        : ipr::rendering::FrameRecorder::kNoGroup;
    struct Copy {
        id<MTLTexture> source;
        MTLOrigin sourceOrigin;
        MTLSize size;
        id<MTLTexture> destination;
        MTLOrigin destinationOrigin;
    };
    std::vector<Copy> copies;
    std::vector<ComputeTaskDraw> dispatches;
    uint64_t dispatchTexels = 0;
    TaskInputs sources;
    for (size_t index = 0; index < items.size(); ++index) {
        Item &item = items[index];
        if (!item.content) {
            continue;
        }
        const Group &group = groups[groupOfItem[index]];
        const size_t member = memberIndex[index];
        const size_t page = group.layout.pageOfRequest[member];
        const ipr::Rect &placed = group.layout.rects[member];
        id<MTLTexture> texture = group.textures[page];
        StagingTarget target;
        target.texture = texture;
        target.originX = static_cast<uint32_t>(placed.origin.x);
        target.originY = static_cast<uint32_t>(placed.origin.y);
        target.width = item.width;
        target.height = item.height;
        target.dispatches = &dispatches;
        if (!texture) {
            // The page could not be acquired: each of its rasters goes through a batch of its own,
            // so one oversized frame degrades instead of failing every member again next frame.
            if (fallsBackToSingleBatches_) {
                const CGRect rect = CGRectMake(item.destinationOrigin.x, item.destinationOrigin.y, item.width, item.height);
                rasterized[index] = item.region ? item.content->renderRegion(item.destination, rect, *item.region, context)
                                                : item.content->render(item.destination, rect, context);
            }
            continue;
        }
        // A computed raster's dispatches write every texel of its region; a region that fails is
        // not copied, so nothing else of the staging texture is written or read.
        rasterized[index] = item.content->rasterize(target, item.region, context);
        if (!rasterized[index]) {
            continue;
        }
        if (group.staging == RasterStaging::compute) {
            dispatchTexels += (uint64_t)item.width * item.height;
        }
        copies.push_back({texture, MTLOriginMake(target.originX, target.originY, 0), MTLSizeMake(item.width, item.height, 1),
            item.destination, item.destinationOrigin});
    }
    for (const Group &group : groups) {
        for (id<MTLTexture> texture : group.textures) {
            if (texture) {
                sources.append(texture);
            }
        }
    }
    if (context.frameMetrics) {
        context.frameMetrics->atlasDispatches += dispatches.size();
        context.frameMetrics->atlasDispatchTexels += dispatchTexels;
    }

    id<MTLCommandBuffer> commandBuffer = context.currentCommandBuffer;
    if (!dispatches.empty()) {
        // The dispatches write the staging pages.
        encodeComputePass(commandBuffer, context.frameMetrics.get(), TaskInputs{}, sources, [dispatches = std::move(dispatches)](id<MTLComputeCommandEncoder> encoder) {
            for (const ComputeTaskDraw &dispatch : dispatches) {
                dispatch(encoder);
            }
        });
    }
    if (!copies.empty()) {
        for (const Copy &copy : copies) {
            countBlitCopy(context.frameMetrics.get(), copy.size);
        }
        std::vector<ipr::rendering::BlitStep> steps;
        steps.reserve(copies.size());
        for (const Copy &copy : copies) {
            steps.push_back(ipr::rendering::BlitStep::copy(context.surface(copy.source), (uint32_t)copy.sourceOrigin.x,
                (uint32_t)copy.sourceOrigin.y, (uint32_t)copy.size.width, (uint32_t)copy.size.height,
                context.surface(copy.destination), (uint32_t)copy.destinationOrigin.x, (uint32_t)copy.destinationOrigin.y));
        }
        encodeBlitSteps(commandBuffer, context.frameMetrics.get(), std::move(steps));
    }
    if (operationGroup != ipr::rendering::FrameRecorder::kNoGroup) {
        auto &group = recorder->group(operationGroup);
        for (size_t index = 0; index < items.size(); ++index) {
            const Item &item = items[index];
            if (!item.content) {
                continue;
            }
            ipr::rendering::ContentRasterization rasterization;
            rasterization.content = item.content;
            rasterization.destination = context.surface(item.destination);
            rasterization.destinationX = (uint32_t)item.destinationOrigin.x;
            rasterization.destinationY = (uint32_t)item.destinationOrigin.y;
            rasterization.width = item.width;
            rasterization.height = item.height;
            rasterization.regionOnly = item.region.has_value();
            if (item.region) {
                rasterization.region = *item.region;
            }
            rasterization.rasterized = rasterized[index];
            group.rasterizations.push_back(std::move(rasterization));
        }
        recorder->endGroup(operationGroup);
    }
    for (size_t index = 0; index < items.size(); ++index) {
        if (items[index].completion) {
            items[index].completion(rasterized[index]);
        }
    }
}

bool ContentRasterizer::render(id<MTLTexture> texture, CGRect atlasRect, RenderContext &context) {
    if (rasterStaging() == RasterStaging::none || !texture) {
        return false;
    }
    bool rasterized = false;
    AtlasUpdateBatch batch(static_cast<int>(std::max(texture.width, texture.height)), false);
    batch.add(*this, texture, atlasRect, std::nullopt, context, [&rasterized](bool result) { rasterized = result; });
    batch.encode(context);
    return rasterized;
}

bool ContentRasterizer::renderRegion(id<MTLTexture> texture, CGRect atlasRect, ipr::Rect region, RenderContext &context) {
    if (rasterStaging() == RasterStaging::none || !rendersRegions() || !texture) {
        return false;
    }
    bool rasterized = false;
    AtlasUpdateBatch batch(static_cast<int>(std::max(texture.width, texture.height)), false);
    batch.add(*this, texture, atlasRect, region, context, [&rasterized](bool result) { rasterized = result; });
    batch.encode(context);
    return rasterized;
}

} // namespace ipr::metal
