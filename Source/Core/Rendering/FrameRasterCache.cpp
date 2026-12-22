//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Raster cache decisions: which subtree rasters are reused and which are stored.
// The backend supplies surface retention out of its pool (`FrameTraversalBackend::retainSurfaceForCache`).

#include "Rendering/FrameBuilder.h"
#include "Rendering/LayerGeometry.h"
#include <algorithm>

namespace ipr::rendering {

double rasterRegenerationCost(const RasterRect &raster, size_t layers) {
    return static_cast<double>(raster.pixelWidth) * raster.pixelHeight * static_cast<double>(std::max<size_t>(layers, 1));
}

std::shared_ptr<RenderContent> FrameBuilder::reuseRaster(size_t node, const RenderContext &context) {
    if (!scene_.composition().nodes[node].rastersOffscreen()) {
        return nullptr;
    }
    const auto &state = scene_.rasterCacheState(node);
    if (!state.eligible) {
        if (context.frameMetrics && rasterCacheEnabled_) {
            context.frameMetrics->rasterCacheIneligible += 1;
        }
        return nullptr;
    }
    const auto &layer = scene_.layers()[node];
    const Rect boundingBox = layerBounds(context.instance).boundingBox;
    const RasterRect raster = offscreenRaster(layer, boundingBox, context);
    // The raster's placement, as `configureOffscreen` gives its context.
    const auto placement = rasterSpace(context).targetMapping.translated(
        {raster.pixelMinX / context.renderScale, raster.pixelMinY / context.renderScale}
    );
    const RasterCacheKey key = {
        state.revision,
        raster,
        context.renderScale,
        state.routingSignature,
        state.readsTargetPixelGrid ? std::optional(placement) : std::nullopt
    };
    const auto cached = rasterCache_.find(layer, key);
    if (!cached) {
        if (context.frameMetrics) {
            auto &metrics = *context.frameMetrics;
            switch (rasterCache_.missReason(layer, key)) {
                case RasterCacheMiss::absent:
                    metrics.rasterCacheMissAbsent += 1;
                    break;
                case RasterCacheMiss::pending:
                    metrics.rasterCacheMissPending += 1;
                    break;
                case RasterCacheMiss::revision:
                    metrics.rasterCacheMissRevision += 1;
                    break;
                case RasterCacheMiss::routing:
                    metrics.rasterCacheMissRouting += 1;
                    break;
                case RasterCacheMiss::geometry:
                    metrics.rasterCacheMissGeometry += 1;
                    break;
                case RasterCacheMiss::dependencies:
                    // Only backdrop results have dependencies.
                    break;
            }
        }
        return nullptr;
    }
    RenderContext composite = context;
    composite.opacity = context.opacity * scene_.opacity(node);
    if (!layer->filters().empty()) {
        const auto &chain = layerFilterChain(node);
        if (const auto fold = foldedColor(chain);
            !foldsIntoSubtree(scene_.opacity(node), chain, fold, context.tint)) {
            applyFoldedColor(composite, fold);
        }
    }
    const auto clip = outputClipForLayer(*layer, context);
    auto entry = entryCompositing(
        cached,
        layer,
        cropBounds(pointRect(raster, context.renderScale)),
        clip ? cropBounds(*clip) : std::nullopt,
        composite.opacity,
        composite.tint,
        rasterMapping(context),
        cropBounds(boundingBox)
    );
    if (entry) {
        appendRoundedClip(*entry, *layer, context.mapping);
        results(node) = {entry};
    }
    if (context.frameMetrics) {
        context.frameMetrics->rasterCacheHits += 1;
    }
    return cached;
}

void FrameBuilder::rememberRaster(
    const std::shared_ptr<RenderContent> &result,
    size_t node,
    const RasterRect &raster,
    double scale,
    const ContextMapping &placement,
    FrameTraversalBackend &backend
) {
    const auto &layer = scene_.layers()[node];
    const auto &state = scene_.rasterCacheState(node);
    if (!state.eligible || layer->rasterRevision() != state.revision || result->state != RenderState::Ready) {
        return;
    }
    if (result->sdfEffect || !result->surface) {
        return;
    }
    // An image shadow is drawn from the result each frame (`imageShadowContent`); a reused raster would draw
    // without it, so such a layer is not cached.
    if (scene_.nodes()[node].hasImageShadow) {
        return;
    }
    // A mask is drawn over the layer's raster each frame (`drawLayerMask`); a reused raster would draw
    // without it, so a masked layer is not cached.
    if (scene_.nodes()[node].hasMask) {
        return;
    }
    const uint64_t bytes = backend.allocatedBytes(result->surface);
    rasterCache_.store(
        layer,
        {state.revision, raster, scale, state.routingSignature, state.readsTargetPixelGrid ? std::optional(placement) : std::nullopt},
        bytes,
        [&]() -> std::shared_ptr<RenderContent> {
            if (!backend.retainSurfaceForCache(result->surface)) {
                return nullptr;
            }
            return std::make_shared<RenderContent>(*result);
        },
        rasterRegenerationCost(raster, scene_.subtreeEnd(node) - node)
    );
}

} // namespace ipr::rendering
