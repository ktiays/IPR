//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/BackdropCapture.h"
#include "Rendering/BackdropUpdate.h"
#include "Rendering/LayerGeometry.h"
#include "Scene/BackdropLayer.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace ipr::rendering {

namespace {

bool damageDrawingEnabled() {
    static const bool enabled = [] {
        const char *value = std::getenv("IPR_FULL_REDRAW");
        return !(value && value[0] == '1');
    }();
    return enabled;
}

bool pixelBoundsIntersect(PixelBounds a, PixelBounds b) {
    return !isEmptyPixelBounds(intersectedPixelBounds(a, b));
}

} // namespace

std::optional<PixelBounds> FrameBuilder::damageDrawClip(const PixelBounds &extent) const {
    if (scene_.fullDamage()) {
        return std::nullopt;
    }
    // Start with the bounding rectangle of the frame damage.
    PixelBounds clip = intersectedPixelBounds(scene_.damage().boundingBox(), extent);
    if (isEmptyPixelBounds(clip)) {
        return PixelBounds{};
    }
    if (const auto *update = scene_.backdropUpdate()) {
        for (const auto &record : update->records()) {
            if (!record.state || !record.state->group) {
                continue;
            }
            const auto &group = *record.state->group;
            const auto *buffer = group.buffer.get();
            const bool keepsBuffer = buffer && buffer->target == backdropTarget_ && buffer->output && buffer->persistent &&
                                     (record.state->dueSeed != update->seed() ||
                                         (group.finalizeSeed == update->seed() && group.recaptureRegion.empty()));
            const bool inPlace =
                !group.items.empty() && std::all_of(group.items.begin(), group.items.end(), [&](const auto &item) {
                    return item.inPlace && item.node != noNode && scene_.canCompositeBackdropFilter(item.node);
                });
            if (keepsBuffer || inPlace) {
                continue;
            }
            for (const auto &rect : group.visibleRegion) {
                clip = unitedPixelBounds(clip, rect);
            }
            for (const auto &item : group.items) {
                clip = unitedPixelBounds(clip, item.deviceRegion);
                if (item.node != noNode) {
                    clip = unitedPixelBounds(clip, scene_.frameBounds(item.node));
                }
            }
        }
    }
    return intersectedPixelBounds(clip, extent);
}

PixelBounds FrameBuilder::damageSurfaceClip(const PixelBounds &copyClip, const PixelBounds &extent, double renderScale) const {
    PixelBounds surfaceClip = copyClip;
    if (const auto *update = scene_.backdropUpdate()) {
        for (const auto &record : update->records()) {
            if (!record.state || !record.state->group) {
                continue;
            }
            const auto &group = *record.state->group;
            const auto *buffer = group.buffer.get();
            const bool keepsBuffer = buffer && buffer->target == backdropTarget_ && buffer->output && buffer->persistent &&
                                     (record.state->dueSeed != update->seed() ||
                                         (group.finalizeSeed == update->seed() && group.recaptureRegion.empty()));
            const bool inPlace =
                !group.items.empty() && std::all_of(group.items.begin(), group.items.end(), [&](const auto &item) {
                    return item.inPlace && item.node != noNode && scene_.canCompositeBackdropFilter(item.node);
                });
            if (keepsBuffer) {
                continue;
            }
            if (inPlace) {
                for (const auto &item : group.items) {
                    if (pixelBoundsIntersect(item.deviceRegion, copyClip)) {
                        surfaceClip = unitedPixelBounds(surfaceClip, item.deviceRegion.grownByAPixel());
                    }
                }
                continue;
            }
            // A recapturing backdrop may read pixels outside its visible region for its margin,
            // displacement reach and downsample footprint. Grow the damage surface so those reads see
            // the same underlying pixels as a full-frame draw; only `copyClip` is copied back.
            double marginPoints = group.maximumDisplacement;
            for (const auto &item : group.items) {
                if (item.node == noNode || item.node >= scene_.layers().size()) {
                    continue;
                }
                const auto &layer = *scene_.layers()[item.node];
                double itemMargin = chainInputMargin(layer);
                if (const auto *backdrop = dynamic_cast<const BackdropLayer *>(&layer)) {
                    itemMargin = std::max(itemMargin, backdrop->marginWidth());
                }
                marginPoints = std::max(marginPoints, itemMargin);
            }
            const int32_t pad = static_cast<int32_t>(std::ceil(marginPoints * renderScale)) +
                backdropSamplingOutset(group.scale()) + 2;
            const auto grow = [pad](PixelBounds rect) {
                if (isEmptyPixelBounds(rect)) {
                    return rect;
                }
                return PixelBounds{rect.x - pad, rect.y - pad, rect.width + 2 * pad, rect.height + 2 * pad};
            };
            for (const auto &rect : group.visibleRegion) {
                surfaceClip = unitedPixelBounds(surfaceClip, grow(rect));
            }
            for (const auto &item : group.items) {
                surfaceClip = unitedPixelBounds(surfaceClip, grow(item.deviceRegion));
            }
        }
    }
    surfaceClip = intersectedPixelBounds(surfaceClip, extent);
    if (isEmptyPixelBounds(surfaceClip)) {
        return surfaceClip;
    }
    // Keep even pixel origins so 2x2 fragment quads (and screen-space derivatives such as
    // `fwidth` in rounded-clip coverage) match the parity of a full-frame draw at (0, 0).
    const int32_t alignedX = surfaceClip.x & ~1;
    const int32_t alignedY = surfaceClip.y & ~1;
    surfaceClip.width += surfaceClip.x - alignedX;
    surfaceClip.height += surfaceClip.y - alignedY;
    surfaceClip.x = alignedX;
    surfaceClip.y = alignedY;
    return surfaceClip;
}

void FrameBuilder::cullNodesOutside(PixelBounds clip) {
    const auto &nodes = scene_.nodes();
    const auto &composition = scene_.composition().nodes;
    const size_t count = nodes.size();
    culledNodes_.assign(count, false);
    // Whether a node's whole subtree is drawn: a node read by another (a filter source, an output, a
    // portal's source, a mask) or below a drawn node whose result spreads or moves what its subtree draws
    // (filters, an image shadow, a mesh, a portal replay). Elsewhere a node outside the clip draws only
    // pixels the frame keeps.
    std::vector<bool> drawsWhole(count, false);
    if (const auto *update = scene_.backdropUpdate(); !drawClip_ && update) {
        for (const auto &record : update->records()) {
            if (!record.state || !record.state->group || record.state->group->items.size() < 2 ||
                !pixelBoundsIntersect(record.state->deviceRect, clip)) {
                continue;
            }
            const auto &buffer = record.state->group->buffer;
            if (buffer && buffer->capturingNode < count && buffer->capturingLayerID == scene_.layers()[buffer->capturingNode]->renderID()) {
                drawsWhole[buffer->capturingNode] = true;
            }
        }
    }
    for (NodeID node = 0; node < count; ++node) {
        const NodeID parent = nodes[node].parent;
        const bool readByAnother = (node < composition.size() && composition[node].hasConsumers) || nodes[node].isMask;
        if (drawsWhole[node] || readByAnother || (parent != noNode && parent < count && drawsWhole[parent])) {
            drawsWhole[node] = true;
            continue;
        }
        if (!pixelBoundsIntersect(scene_.frameBounds(node), clip)) {
            culledNodes_[node] = node != 0;
            continue;
        }
        const auto &sceneNode = nodes[node];
        drawsWhole[node] = sceneNode.hasFilters || sceneNode.hasImageShadow || sceneNode.meshed || sceneNode.replaysSource ||
                           (node < composition.size() && (composition[node].meshed || (!drawClip_ && composition[node].rastersOffscreen())));
    }
    if (drawClip_) {
        return;
    }
    // A source may be reached through an ancestor whose own frame bounds are empty.
    for (NodeID node = count; node-- > 0;) {
        const NodeID parent = nodes[node].parent;
        if (!culledNodes_[node] && parent != noNode) {
            culledNodes_[parent] = false;
        }
    }
}

FrameBuildResult FrameBuilder::buildFrame(const RenderContext &root, const SurfaceRef &drawable, FrameBuildBackend &backend) {
    FrameBuildResult result;
    FrameMetrics *metrics = root.frameMetrics.get();

    scene_.beginIncrementalFrame();
    struct BuildFrameGuard {
        FrameBuilder &builder;
        explicit BuildFrameGuard(FrameBuilder &owner) : builder(owner) {
            builder.buildingFrame_ = true;
        }
        ~BuildFrameGuard() {
            builder.buildingFrame_ = false;
            builder.flushPendingPreparedFilterInvalidations();
        }
    } buildGuard(*this);
    beginOutputFrame();
    scene_.needsOutputUpdate = [this](const auto &output) {
        return needsOutputUpdate(output);
    };
    beginTraversal();
    filterBindings_.clear();
    frameSourceSurfaces_.clear();
    contentAtlases_.beginFrame();
    cornerMasksReadFrameTarget_ = false;
    drawClip_.reset();
    culledNodes_.clear();
    result.start = backend.clock();
    // A request to redraw everything damages the whole frame and recaptures every backdrop.
    if (backend.takeWholeFrameRedraw()) {
        scene_.invalidateWholeFrame();
    }
    prepareFrameGeometry(backend.rootLayer(), backend.renderTree(), root.renderScale, backend);
    buildSceneComposition();
    prepareSDFStates(root.drawablePixelSize, root.renderScale, backend);
    // The renderer draws one target.
    backdropTarget_ = backend.targetIdentity();
    scene_.updateBackdrops(
        backend.currentTime(),
        {0, 0, (int32_t)root.drawablePixelSize.width, (int32_t)root.drawablePixelSize.height},
        root.renderScale,
        backdropTarget_
    );
    backend.verifyScene();
    pruneLayerDiagnostics();
    backend.sceneDidUpdate();
    if (metrics) {
        metrics->analyzedLayers = scene_.layers().size();
        metrics->recomputedLayers = scene_.recomputedNodes();
        const auto &damage = scene_.damage();
        const auto damageBounds = damage.boundingBox();
        metrics->damageRects = damage.rects().size();
        metrics->damagePixels = damage.rectArea();
        metrics->damageBoundsPixels = uint64_t(damageBounds.width) * uint64_t(damageBounds.height);
        metrics->fullDamage = scene_.fullDamage();
        metrics->sceneCompositionBuilds = scene_.compositionChanged() ? 1 : 0;
        metrics->dependencyBuilds = scene_.dependencyBuilds() - dependencyBuildsReported_;
    }
    dependencyBuildsReported_ = scene_.dependencyBuilds();
    result.analyzed = backend.clock();

    // Damage redraw requires a retained target holding the complete previous frame.
    const PixelBounds extent{0, 0, (int32_t)root.drawablePixelSize.width, (int32_t)root.drawablePixelSize.height};
    SurfaceRef retainedTarget = damageDrawingEnabled() && backend.retainsFrameTarget() ? backend.frameTarget() : nullptr;
    if (retainedTarget && retainedFrameValid_ && retainedFrameGeneration_ == backend.frameTargetGeneration() &&
        retainedFrameExtent_ == extent) {
        drawClip_ = damageDrawClip(extent);
        if (drawClip_ && *drawClip_ == extent) {
            drawClip_.reset();
        }
    }
    retainedFrameValid_ = false;
    // Window-independent resources are prepared in full for a partial redraw. A filter or a
    // reusable raster may need inputs outside the damage rectangle.
    if (!drawClip_ && extent == scene_.frameExtent()) {
        cullNodesOutside(extent);
    }

    prepareContentResources(root, backend.contents());
    // Composition contexts depend on geometry and the raster cache only; they come before the
    // atlases so that a content rendered by region knows the region its draws read.
    prepareRasterCache(backend);
    backend.beginComposition();
    prepareCompositionContexts(root, backend.traversal());
    collectContentRegions(backend.contents());
    result.prepared = backend.clock();
    updateAtlases(root, backend.contents());
    result.atlased = backend.clock();

    SurfaceRef damageSurface;
    PixelBounds surfaceClip{};
    if (drawClip_ && !isEmptyPixelBounds(*drawClip_)) {
        surfaceClip = damageSurfaceClip(*drawClip_, extent, root.renderScale);
        const uint64_t extentArea = uint64_t(std::max(0, extent.width)) * uint64_t(std::max(0, extent.height));
        const uint64_t surfaceArea = uint64_t(std::max(0, surfaceClip.width)) * uint64_t(std::max(0, surfaceClip.height));
        if (extentArea > 0 && surfaceArea * 4 >= extentArea * 3) {
            drawClip_.reset();
        } else {
            damageSurface = !isEmptyPixelBounds(surfaceClip)
                ? backend.acquireFrameSurface(static_cast<size_t>(surfaceClip.width), static_cast<size_t>(surfaceClip.height))
                : nullptr;
            if (!damageSurface) {
                drawClip_.reset();
            }
        }
    }
    if (drawClip_ && isEmptyPixelBounds(*drawClip_)) {
        culledNodes_.assign(scene_.nodes().size(), true);
    } else if (drawClip_) {
        cullNodesOutside(surfaceClip);
        pruneUnconsumedContexts();
    }
    if (metrics) {
        metrics->damageDrawnPixels = drawClip_ ? uint64_t(std::max(0, drawClip_->width)) * uint64_t(std::max(0, drawClip_->height))
                                               : uint64_t(extent.width) * uint64_t(extent.height);
        metrics->culledLayers = (uint64_t)std::count(culledNodes_.begin(), culledNodes_.end(), true);
    }

    // Sources before consumers (`executionOrder`): each node's entries, a reused raster published
    // again, and the entries filter sources read.
    for (const auto node : scene_.composition().executionOrder) {
        if (node < culledNodes_.size() && culledNodes_[node]) {
            results_[node].clear();
            continue;
        }
        if (context(node) && !reusesRaster(node)) {
            results_[node] = renderContentsForLayer(node, backend.traversal());
        }
        if (const auto &cached = cachedRasters_[node] ? cachedRasters_[node] : cachedProjectionBases_[node]) {
            RenderContext local = *context(node);
            if (scene_.composition().nodes[node].projected) {
                local.mapping = {};
                local.clipRect.reset();
                local.targetBounds.reset();
            }
            if (const auto childContext = offscreenContextForLayer(node, local)) {
                // The copy runs in the node's raster context, made only when a copy is needed.
                std::unique_ptr<RasterExecution> execution;
                publishLayerOutput(node, cached, *childContext, [&](const OutputCopy &copy) {
                    if (!execution) {
                        execution = backend.traversal().rasterExecution(*childContext);
                    }
                    return execution->copyOutput(copy);
                });
            }
        }
        if (scene_.composition().nodes[node].hasConsumers && !results_[node].empty()) {
            sourceResults_[node] = results_[node].front();
        }
    }
    ContentList contents = std::move(results_[0]);
    result.composited = backend.clock();

    if (retainedTarget) {
        // The frame is drawn into the retained target, which the backend copies into the drawable. A frame
        // that redraws its damage draws into a frame-sized surface of the pool, cleared, exactly as a whole
        // frame is drawn (its backdrops capture it at the frame's origin), and copies the drawn region into
        // the retained target; what lies outside the region is not read. Entries outside the region that
        // hold no surface of their own are left out (a backdrop group among them draws nothing).
        SurfaceRef target = retainedTarget;
        result.redrewDamage = drawClip_.has_value();
        if (drawClip_ && isEmptyPixelBounds(*drawClip_)) {
            // Nothing changed: the retained target is presented as it is.
            retainedFrameValid_ = true;
            retainedFrameGeneration_ = backend.frameTargetGeneration();
            retainedFrameExtent_ = extent;
            result.target = retainedTarget;
            return result;
        }
        if (drawClip_) {
            target = damageSurface;
            const double scale = root.renderScale;
            const PixelBounds clip = surfaceClip;
            std::erase_if(contents, [&](const std::shared_ptr<RenderContent> &entry) {
                if (!entry || entry->pooled || entry->maskDraw || entry->referencedOutput || entry->transparentSourceClip) {
                    return false;
                }
                const Rect frame = standardized(entry->frame);
                const PixelBounds pixels{(int32_t)std::floor(frame.origin.x * scale) - 1, (int32_t)std::floor(frame.origin.y * scale) - 1,
                    (int32_t)std::ceil(frame.size.width * scale) + 3, (int32_t)std::ceil(frame.size.height * scale) + 3};
                return !pixelBoundsIntersect(pixels, clip);
            });
        }
        if (metrics) {
            metrics->frameTarget = reinterpret_cast<uintptr_t>(target ? target->backendObject() : nullptr);
        }
        if (recorder_) {
            recorder_->setFrameTarget(target);
            recorder_->setPresentedSurface(drawable);
        }
        CaptureTarget capture = {target, Size{root.drawablePixelSize.width, root.drawablePixelSize.height}, Point{}};
        capture.isFrameTarget = true;
        if (damageSurface) {
            capture.groupSurface = true;
            capture.surfaceRect = {
                surfaceClip.x,
                surfaceClip.y,
                surfaceClip.x + surfaceClip.width,
                surfaceClip.y + surfaceClip.height,
            };
        }
        backend.drawRootList(contents, target, backend.isSampleable(target) ? &capture : nullptr);
        releaseFrameSDFSurfaces(backend);
        if (damageSurface) {
            backend.copyFrameRegion(
                damageSurface,
                {drawClip_->x - surfaceClip.x, drawClip_->y - surfaceClip.y},
                retainedTarget,
                *drawClip_
            );
            backend.releaseFrameSurface(damageSurface);
        }
        retainedFrameValid_ = true;
        retainedFrameGeneration_ = backend.frameTargetGeneration();
        retainedFrameExtent_ = extent;
        result.target = retainedTarget;
        return result;
    }

    // Backdrops sample the frame's target directly. When the drawable cannot be sampled the frame is
    // drawn into one full-frame target and copied once at the end.
    SurfaceRef target = drawable;
    const bool containsBackdrop = scene_.composition().nodes[0].containsBackdrop;
    if ((containsBackdrop || cornerMasksReadFrameTarget_) && !backend.isSampleable(drawable)) {
        if (SurfaceRef frameTarget = backend.frameTarget()) {
            target = frameTarget;
            if (metrics && !containsBackdrop) {
                metrics->cornerMaskFrameTargets += 1;
            }
        }
    }
    if (metrics) {
        metrics->frameTarget = reinterpret_cast<uintptr_t>(target ? target->backendObject() : nullptr);
    }
    // Record the frame target and presented surface for scheduling.
    if (recorder_) {
        recorder_->setFrameTarget(target);
        recorder_->setPresentedSurface(drawable);
    }
    CaptureTarget capture = {target, Size{root.drawablePixelSize.width, root.drawablePixelSize.height}, Point{}};
    capture.isFrameTarget = true;
    // Always drawn, so the target is cleared even when nothing remains.
    backend.drawRootList(contents, target, backend.isSampleable(target) ? &capture : nullptr);
    releaseFrameSDFSurfaces(backend);
    result.target = target;
    return result;
}

} // namespace ipr::rendering
