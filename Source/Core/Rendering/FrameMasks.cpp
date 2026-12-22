//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/LayerMask.h"
#include "Rendering/RectGeometry.h"

// Layer masks: mask context setup, mask surface
// rendering, and surface release. The mask is laid out as a sublayer in the masked layer's raster
// (with white tint, opacity 1, and no clip) and sampled during composition (`LayerMaskDraw`).

namespace ipr::rendering {

std::shared_ptr<RenderContext> FrameBuilder::maskContextForLayer(size_t node, const RenderContext &layerContext) const {
    const NodeID mask = scene_.composition().nodes[node].mask;
    auto context = std::make_shared<RenderContext>(layerContext);
    context->instance = mask;
    // Prepare the mask subtree with neutral tint, unit opacity, and no clip.
    context->mapping = sublayerMapping(layerContext.mapping, mask);
    context->opacity = 1;
    context->tint = {1, 1, 1};
    context->clipRect.reset();
    context->deferredBoundsClip.reset();
    context->deferredInputClip_.reset();
    context->deferredInputBounds_.reset();
    // The mask applies to what the layer draws; an image shadow reaches beyond the layer's raster.
    if (scene_.nodes()[node].hasImageShadow && node < layerBounds_.size()) {
        const Rect box = layerBounds_[node].boundingBox;
        if (!isNullRect(box) && !isInfiniteRect(box)) {
            context->targetBounds = layerContext.mapping.apply(box);
        }
    }
    return context;
}

ContentList FrameBuilder::takeMaskContents(size_t node) {
    const NodeID mask = scene_.composition().nodes[node].mask;
    if (mask == noNode || mask >= results_.size()) {
        return {};
    }
    const auto &layer = scene_.layers()[node];
    if (layer->compositingMode() != CompositingMode::SourceOver) {
        reportOnceForLayer(
            layer,
            LayerDiagnosticUnbuiltMask,
            "has a mask and a compositing mode other than source-over, whose composition with the backdrop is not built; "
            "the mask multiplies the blended layer"
        );
    }
    ContentList contents = std::move(results_[mask]);
    results_[mask].clear();
    return contents;
}

std::shared_ptr<RenderContent> FrameBuilder::drawLayerMask(
    size_t node,
    const ContentList &maskContents,
    const RenderContext &rasterContext,
    const Rect &coverage,
    const std::function<std::unique_ptr<RasterExecution>(const RenderContext &)> &execution,
    bool &failed
) {
    failed = false;
    const auto &layer = scene_.layers()[node];
    const bool inverts = scene_.nodes()[node].invertsMask;
    std::optional<Rect> extent;
    ContentList drawn;
    for (const auto &entry : maskContents) {
        if (!entry || entry->state == RenderState::Empty || isNullRect(entry->frame)) {
            continue;
        }
        extent = extent ? unionRects(*extent, entry->frame) : entry->frame;
        drawn.push_back(entry);
    }
    // A mask that draws nothing needs no surface: non-inverted masking draws nothing, and inverted
    // masking with an empty mask leaves the input unchanged.
    if (drawn.empty()) {
        return nullptr;
    }
    const double scale = rasterContext.renderScale;
    const auto pixels = layerMaskPixelBounds(extent, coverage, scale, inverts);
    if (!pixels) {
        return nullptr;
    }
    const double x = (*pixels)[0];
    const double y = (*pixels)[1];
    const double width = (*pixels)[2] - x;
    const double height = (*pixels)[3] - y;
    if (width > maximumTextureDimension_ || height > maximumTextureDimension_) {
        failed = true;
        reportOnceForLayer(layer, LayerDiagnosticMaskTooLarge, "has a mask whose surface exceeds the device's texture size; it draws nothing");
        return nullptr;
    }
    clearLayerDiagnostic(layer, LayerDiagnosticMaskTooLarge);
    const AttributionScope attribution(recorder_, RenderPassReason::mask, layer.get());
    // The mask surface's context: the raster's, moved to the surface's pixels, with the mask node's state.
    RenderContext maskContext = rasterContext;
    maskContext.instance = scene_.composition().nodes[node].mask;
    maskContext.targetMapping = rasterContext.targetMapping.translated({x / scale, y / scale});
    maskContext.mapping.offset = {rasterContext.mapping.offset.x - x / scale, rasterContext.mapping.offset.y - y / scale};
    maskContext.targetSize = {width / scale, height / scale};
    maskContext.drawablePixelSize = {width, height};
    maskContext.opacity = 1;
    maskContext.tint = {1, 1, 1};
    maskContext.clipRect.reset();
    maskContext.targetBounds = Rect{0, 0, width / scale, height / scale};
    maskContext.deferredBoundsClip.reset();
    maskContext.deferredInputClip_.reset();
    maskContext.deferredInputBounds_.reset();
    maskContext.compositeClips.clear();
    ContentList moved;
    moved.reserve(drawn.size());
    for (const auto &entry : drawn) {
        moved.push_back(offsetEntry(entry, -x / scale, -y / scale));
    }
    const auto run = execution(maskContext);
    const SurfaceRef surface = run ? run->acquireRasterSurface() : nullptr;
    if (!surface) {
        failed = true;
        return nullptr;
    }
    // Clear the mask surface and draw the mask layer into it; regions with no mask geometry stay
    // transparent, which inverted masking preserves.
    run->drawList(moved, surface, nullptr);
    if (rasterContext.frameMetrics) {
        rasterContext.frameMetrics->layerMasks += 1;
        rasterContext.frameMetrics->layerMaskPixels += (uint64_t)width * (uint64_t)height;
    }
    auto mask = std::make_shared<RenderContent>();
    mask->layer = layer;
    mask->surface = surface;
    mask->pooled = true;
    mask->frame = {x / scale, y / scale, width / scale, height / scale};
    const auto &description = surface->description();
    mask->atlasRect = {0, 0, width / (double)description.allocatedWidth, height / (double)description.allocatedHeight};
    mask->sampleRect = mask->atlasRect;
    mask->opacity = 1;
    mask->encoding = colorEncoding();
    mask->state = RenderState::Ready;
    return mask;
}

bool FrameBuilder::releasesConsumedMask(const RenderContent &content) const {
    const auto &mask = content.maskDraw;
    if (!mask || !mask->pooled || !mask->surface) {
        return false;
    }
    return releasesMaskSurface(mask->surface);
}

bool FrameBuilder::releasesMaskSurface(const SurfaceRef &surface) const {
    if (!surface) {
        return false;
    }
    for (const auto &[node, source] : sourceResults_) {
        if (source && source->maskDraw && source->maskDraw->surface &&
            source->maskDraw->surface->backendObject() == surface->backendObject()) {
            return false;
        }
    }
    return true;
}

std::optional<FrameBuilder::SplitLayerMask> FrameBuilder::splitLayerMask(ContentList &contents, const Layer *layer) const {
    if (!layer) {
        return std::nullopt;
    }
    std::shared_ptr<RenderContent> carrier;
    std::shared_ptr<DeferredGroup> group;
    for (const auto &entry : contents) {
        if (!entry || entry->state == RenderState::Empty) {
            continue;
        }
        if (entry->maskDraw) {
            if (group || (carrier && (carrier->maskDraw->surface != entry->maskDraw->surface ||
                                         carrier->maskDraw->inverts != entry->maskDraw->inverts))) {
                return std::nullopt;
            }
            carrier = carrier ? carrier : entry;
            continue;
        }
        const auto &deferred = entry->deferredGroup;
        if (deferred && deferred->masked && !deferred->deferredMask && deferred->layer.lock().get() == layer) {
            if (carrier || group) {
                return std::nullopt;
            }
            group = deferred;
            continue;
        }
        // An entry the mask does not cover.
        return std::nullopt;
    }
    SplitLayerMask split;
    if (group) {
        group->deferredMask = std::make_shared<DeferredGroup::DeferredMask>();
        split.group = group;
        split.inverts = layer->invertsMask();
        return split;
    }
    if (!carrier) {
        return std::nullopt;
    }
    const LayerMaskDraw &draw = *carrier->maskDraw;
    // The mask surface's drawn texels in the carrier's points: the carrier's texture coordinates map to the
    // mask's by `draw.transform` (`layerMaskTransform`, over the carrier's standardized frame), and its own map
    // linearly onto its frame.
    const Rect frame = standardized(carrier->frame);
    const Rect &atlas = carrier->atlasRect;
    if (!(frame.size.width > 0) || !(frame.size.height > 0) || atlas.size.width == 0 || atlas.size.height == 0 ||
        draw.transform[0] == 0 || draw.transform[1] == 0) {
        return std::nullopt;
    }
    const auto pointOfMask = [](double maskCoordinate, double origin, double size, double atlasOrigin, double atlasSize,
                                 double scale, double offset) {
        const double u = (maskCoordinate - offset) / scale;
        return origin + (u - atlasOrigin) * size / atlasSize;
    };
    const Rect &texels = draw.sampleRect;
    const double x0 = pointOfMask(texels.origin.x, frame.origin.x, frame.size.width, atlas.origin.x, atlas.size.width,
        draw.transform[0], draw.transform[2]);
    const double x1 = pointOfMask(texels.origin.x + texels.size.width, frame.origin.x, frame.size.width, atlas.origin.x,
        atlas.size.width, draw.transform[0], draw.transform[2]);
    const double y0 = pointOfMask(texels.origin.y, frame.origin.y, frame.size.height, atlas.origin.y, atlas.size.height,
        draw.transform[1], draw.transform[3]);
    const double y1 = pointOfMask(texels.origin.y + texels.size.height, frame.origin.y, frame.size.height, atlas.origin.y,
        atlas.size.height, draw.transform[1], draw.transform[3]);
    auto mask = std::make_shared<RenderContent>();
    mask->layer = carrier->layer;
    mask->surface = draw.surface;
    mask->pooled = draw.pooled;
    mask->frame = standardized(Rect{x0, y0, x1 - x0, y1 - y0});
    mask->atlasRect = texels;
    mask->sampleRect = texels;
    mask->opacity = 1;
    mask->encoding = colorEncoding();
    mask->state = RenderState::Ready;
    split.mask = std::move(mask);
    split.inverts = draw.inverts;
    for (auto &entry : contents) {
        if (entry && entry->maskDraw) {
            auto copy = std::make_shared<RenderContent>(*entry);
            copy->maskDraw = nullptr;
            entry = std::move(copy);
        }
    }
    return split;
}

void FrameBuilder::takeDeferredGroupMask(SplitLayerMask &split, const Point &origin) const {
    if (!split.group) {
        return;
    }
    const auto slot = std::move(split.group->deferredMask);
    split.group->deferredMask = nullptr;
    split.group = nullptr;
    const auto mask = slot ? slot->mask : nullptr;
    split.mask = mask ? offsetEntry(mask, origin.x, origin.y) : nullptr;
}

ContentList FrameBuilder::combineSplitLayerMask(
    ContentList drawn,
    const SplitLayerMask &split,
    const std::function<ContentList(const std::shared_ptr<RenderContent> &)> &projectMask,
    ProjectionBackend &backend,
    const RenderContext &context
) {
    std::shared_ptr<RenderContent> mask;
    if (split.mask && split.mask->surface) {
        // Project the mask through the masked layer's transform (without the mesh) into target space.
        const ContentList projected = projectMask(split.mask);
        if (split.mask->pooled && releasesMaskSurface(split.mask->surface)) {
            backend.releaseSurface(split.mask->surface, context);
        }
        for (const auto &entry : projected) {
            if (entry && entry->state == RenderState::Failed) {
                return {entry};
            }
            if (!mask && entry && entry->state == RenderState::Ready && entry->surface) {
                mask = entry;
            }
        }
    }
    // Combine the rendered layer with its mask (standard alpha multiply or inverted), sampled in target space.
    ContentList result;
    bool consumed = false;
    for (auto &entry : drawn) {
        if (!entry || entry->state != RenderState::Ready || !entry->surface) {
            result.push_back(entry);
            continue;
        }
        if (applyLayerMask(*entry, mask.get(), split.inverts)) {
            consumed = consumed || (mask && entry->maskDraw);
            result.push_back(entry);
        }
    }
    if (mask && mask->pooled && !consumed) {
        backend.releaseSurface(mask->surface, context);
    }
    return result;
}

} // namespace ipr::rendering
