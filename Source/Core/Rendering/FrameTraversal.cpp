//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/FilterChain.h"
#include "Rendering/ContentRegion.h"
#include "Rendering/LayerGeometry.h"
#include "Rendering/RectGeometry.h"
#include "Scene/LayerOutput.h"
#include "Scene/PortalLayer.h"
#include "Scene/SDFLayer.h"
#include <cmath>
#include <variant>

// The scene traversal of the frame builder: each
// node's context, its route and the draw order of its entries. The backend's execution is reached
// through `FrameTraversalBackend`.

namespace ipr::rendering {

namespace {

bool boundsDrawNothing(const Rect &bounds) {
    return isNullRect(bounds) || bounds.size.width <= 0 || bounds.size.height <= 0;
}

ContentList withTransparentSourceClip(ContentList contents, const Layer &layer, const RenderContext &context) {
    const auto clip = context.visibleBounds();
    for (auto &entry : contents) {
        if (!entry || entry->compositingMode != layer.compositingMode() || entry->state == RenderState::Failed ||
            entry->encoding.kind != RenderContentKind::Color) {
            continue;
        }
        entry = std::make_shared<RenderContent>(*entry);
        entry->transparentSourceClip = clip;
    }
    return contents;
}

} // namespace

std::shared_ptr<RenderContent> renderStateEntry(const std::shared_ptr<Layer> &layer, RenderState state, ContentEncoding encoding) {
    auto entry = std::make_shared<RenderContent>();
    entry->layer = layer;
    entry->state = state;
    entry->encoding = encoding;
    return entry;
}

FoldedColor foldedColor(const FilterChain &chain) {
    FoldedColor fold;
    if (chain.foldedColors.empty()) {
        return fold;
    }
    // The node color starts at one here; the inherited color multiplies it where it is drawn.
    std::array<float, 4> color{1, 1, 1, 1};
    for (const auto &factor : chain.foldedColors) {
        color = multiplyDrawColor(color, factor);
    }
    fold.opacity = color[3];
    if (color[3] > 0) {
        fold.tint = {color[0] / color[3], color[1] / color[3], color[2] / color[3]};
    }
    return fold;
}

void applyFoldedColor(RenderContext &context, const FoldedColor &fold) {
    context.opacity *= fold.opacity;
    for (size_t channel = 0; channel < 3; ++channel) {
        context.tint[channel] *= fold.tint[channel];
    }
}

bool foldsIntoSubtree(
    double opacity, const FilterChain &chain, const FoldedColor &fold, const std::array<float, 3> &tint
) {
    if (chain.empty()) {
        return false;
    }
    const bool alphaBelowOne = opacity < 1 || fold.opacity != 1;
    const std::array<float, 3> color{tint[0] * fold.tint[0], tint[1] * fold.tint[1], tint[2] * fold.tint[2]};
    const bool grey = color[0] == color[1] && color[1] == color[2];
    return !((chain.notOpacityCommutative && alphaBelowOne) || (chain.notPerChannel && !grey));
}

void FrameBuilder::setLayerBounds(size_t node, const LayerFrameBounds &bounds) {
    if (layerBounds_.size() <= node) {
        layerBounds_.resize(node + 1);
    }
    layerBounds_[node] = bounds;
}

void FrameBuilder::beginTraversal() {
    clearTraversal();
}

void FrameBuilder::clearTraversal() {
    contexts_.clear();
    results_.clear();
    cachedRasters_.clear();
    cachedProjectionBases_.clear();
    unsupportedLayers_.clear();
    sourceResults_.clear();
    vibrantCoverage_.clear();
    frameSDFCache_.clear();
    frameSDFFieldCache_.clear();
    frameOwnedSDFSurfaces_.clear();
    hasMultipleSDFLayers_ = false;
    sharedOffscreenSource_.clear();
    hasSharedOffscreenConsumers_.clear();
    sharedOffscreenResults_.clear();
    sdfSurfaceCache_.releaseDeferredSurfaces();
}

void FrameBuilder::invalidatePreparedFilters(const Layer &changed, LayerChange change) {
    if (preparedLayerFilters_.empty()) {
        return;
    }
    if (buildingFrame_) {
        if (change == LayerChange::Hierarchy) {
            pendingPreparedFilterClear_ = true;
        } else if (change == LayerChange::Filters) {
            pendingPreparedFilterInvalidations_.push_back(&changed);
        }
        return;
    }
    if (change == LayerChange::Hierarchy) {
        preparedLayerFilters_.clear();
        return;
    }
    if (change == LayerChange::Filters) {
        std::erase_if(preparedLayerFilters_, [&](const auto &entry) {
            const auto layer = entry.second.layer.lock();
            return !layer || layer.get() == &changed;
        });
    }
}

void FrameBuilder::flushPendingPreparedFilterInvalidations() {
    if (pendingPreparedFilterClear_) {
        preparedLayerFilters_.clear();
        pendingPreparedFilterClear_ = false;
        pendingPreparedFilterInvalidations_.clear();
        return;
    }
    if (pendingPreparedFilterInvalidations_.empty()) {
        return;
    }
    std::erase_if(preparedLayerFilters_, [&](const auto &entry) {
        const auto layer = entry.second.layer.lock();
        if (!layer) {
            return true;
        }
        return std::find(
            pendingPreparedFilterInvalidations_.begin(),
            pendingPreparedFilterInvalidations_.end(),
            layer.get()
        ) != pendingPreparedFilterInvalidations_.end();
    });
    pendingPreparedFilterInvalidations_.clear();
}

const FilterChain &FrameBuilder::layerFilterChain(size_t node) const {
    const auto &layer = scene_.layers()[node];
    const auto &state = scene_.backdropState(node);
    const size_t merged = state && state->group ? state->group->mergedFilters.size() : 0;
    if (merged >= layer->filters().size()) {
        static const FilterChain empty;
        return empty;
    }
    auto [entry, inserted] = preparedLayerFilters_.try_emplace(node);
    auto &prepared = entry->second;
    if (inserted || prepared.layer.lock() != layer || prepared.revision != layer->localRevision() || prepared.firstFilter != merged) {
        prepared.layer = layer;
        prepared.revision = layer->localRevision();
        prepared.firstFilter = merged;
        prepared.chain = prepareFilters(layer->filters(), FilterArray::Filters, merged);
    }
    return prepared.chain;
}

std::shared_ptr<RenderContext> FrameBuilder::offscreenContextForLayer(size_t node, const RenderContext &context) const {
    const auto &layer = scene_.layers()[node];
    const RasterRect raster = offscreenRaster(layer, layerBounds_.at(context.instance).boundingBox, context);
    if (!raster.valid) {
        return nullptr;
    }
    auto childContext = std::make_shared<RenderContext>(rasterSpace(context));
    childContext->configureOffscreen(*layer, raster);
    return childContext;
}

void FrameBuilder::prepareCompositionContexts(const RenderContext &root, FrameTraversalBackend &backend) {
    const size_t count = scene_.layers().size();
    contexts_.resize(count);
    results_.resize(count);
    cachedProjectionBases_.assign(count, nullptr);
    cachedRasters_.assign(count, nullptr);
    contexts_[0] = std::make_shared<RenderContext>(root);
    contexts_[0]->instance = 0;
    if (root.frameMetrics) {
        for (const auto &entry : scene_.composition().nodes) {
            root.frameMetrics->culledSubtrees += entry.culledSubtreeRoot ? 1 : 0;
        }
    }
    const auto &compositionNodes = scene_.composition().nodes;
    std::vector<bool> subtreeNeedsTransparentSource(count, false);
    for (size_t index = count; index-- > 0;) {
        bool transparent = needsTransparentSource(scene_.layers()[index]->compositingMode());
        const auto &entry = compositionNodes[index];
        for (const auto child : entry.children) {
            if (child < count && subtreeNeedsTransparentSource[child]) {
                transparent = true;
            }
        }
        if (entry.mask != noNode && entry.mask < count && subtreeNeedsTransparentSource[entry.mask]) {
            transparent = true;
        }
        subtreeNeedsTransparentSource[index] = transparent;
    }

    std::vector<size_t> subtreeEnter(count, 0);
    std::vector<size_t> subtreeExit(count, 0);
    size_t dfsOrder = 0;
    struct SubtreeWalkFrame {
        size_t node = 0;
        size_t nextChild = 0;
    };
    std::vector<SubtreeWalkFrame> walkStack;
    for (size_t rootNode = 0; rootNode < count; ++rootNode) {
        if (subtreeExit[rootNode] != 0) {
            continue;
        }
        walkStack.push_back({rootNode, 0});
        subtreeEnter[rootNode] = ++dfsOrder;
        while (!walkStack.empty()) {
            auto &top = walkStack.back();
            const auto &children = compositionNodes[top.node].children;
            if (top.nextChild < children.size()) {
                const size_t child = children[top.nextChild++];
                if (child < count && subtreeEnter[child] == 0) {
                    subtreeEnter[child] = ++dfsOrder;
                    walkStack.push_back({child, 0});
                }
            } else {
                subtreeExit[top.node] = dfsOrder;
                walkStack.pop_back();
            }
        }
    }
    struct ConsumerEdge {
        size_t source = noNode;
        size_t consumer = noNode;
    };
    std::vector<ConsumerEdge> consumerEdges;
    consumerEdges.reserve(scene_.outputUses().size() + scene_.filterSources().size());
    for (const auto &use : scene_.outputUses()) {
        if (use.source < count) {
            consumerEdges.push_back({use.source, use.consumer});
        }
    }
    for (const auto &binding : scene_.filterSources()) {
        if (binding.consumerNode == noNode) {
            continue;
        }
        const auto source = scene_.resolveSource(binding.source, binding.consumerNode);
        if (source != noNode && source < count) {
            consumerEdges.push_back({source, binding.consumerNode});
        }
    }
    for (const NodeID node : scene_.fieldAndPortalNodes()) {
        if (!scene_.nodes()[node].replaysSource) {
            continue;
        }
        const auto *portal = static_cast<const PortalLayer *>(scene_.layers()[node].get());
        const NodeID parent = scene_.parentNode(node);
        const auto source = portal->sourceLayer();
        if (parent == noNode || parent >= count || !source) {
            continue;
        }
        const auto *copy = dynamic_cast<const SDFLayer *>(scene_.layers()[parent].get());
        const auto *sourceField = dynamic_cast<const SDFLayer *>(source->superlayer());
        if (!copy || !sourceField) {
            continue;
        }
        const NodeID resolvedSource = scene_.resolveSource(source, node);
        const NodeID sourceFieldNode = resolvedSource != noNode ? scene_.parentNode(resolvedSource) : noNode;
        if (sourceFieldNode != noNode && sourceFieldNode < count) {
            consumerEdges.push_back({sourceFieldNode, parent});
        }
    }
    const auto inSubtree = [&](size_t ancestor, size_t target) {
        return target < count && subtreeEnter[ancestor] != 0 && subtreeEnter[target] >= subtreeEnter[ancestor] &&
            subtreeEnter[target] <= subtreeExit[ancestor];
    };
    const auto subtreeHasExternalConsumer = [&](size_t rootNode) {
        for (const auto &edge : consumerEdges) {
            if (inSubtree(rootNode, edge.source) && !inSubtree(rootNode, edge.consumer)) {
                return true;
            }
        }
        return false;
    };
    const auto hasExternalFilterInput = [&](size_t rootNode) {
        for (const auto &binding : scene_.filterSources()) {
            if (binding.consumerNode != rootNode) {
                continue;
            }
            const auto source = scene_.resolveSource(binding.source, rootNode);
            if (source == noNode || !inSubtree(rootNode, source)) {
                return true;
            }
        }
        return false;
    };
    std::vector<size_t> execRank(count, count);
    const auto &executionOrder = scene_.composition().executionOrder;
    for (size_t rank = 0; rank < executionOrder.size(); ++rank) {
        const NodeID orderedNode = executionOrder[rank];
        if (orderedNode < count) {
            execRank[orderedNode] = rank;
        }
    }
    sharedOffscreenSource_.assign(count, noNode);
    hasSharedOffscreenConsumers_.assign(count, false);
    sharedOffscreenResults_.assign(count, {});
    struct SharedOffscreenKey {
        const Layer *layer = nullptr;
        uint64_t revision = 0;
        RasterRect raster{};
        double renderScale = 0;
        uint64_t routingSignature = 0;
        ContextMapping mapping{};
        std::optional<ContextMapping> placement;
        bool compositesFilterOnly = false;
        double opacity = 1;
        std::array<float, 3> tint{1, 1, 1};

        bool operator==(const SharedOffscreenKey &other) const {
            return layer == other.layer && revision == other.revision &&
                   raster.pixelMinX == other.raster.pixelMinX && raster.pixelMinY == other.raster.pixelMinY &&
                   raster.pixelWidth == other.raster.pixelWidth && raster.pixelHeight == other.raster.pixelHeight &&
                   raster.valid == other.raster.valid && raster.phaseX == other.raster.phaseX &&
                   raster.phaseY == other.raster.phaseY && raster.cropX == other.raster.cropX &&
                   raster.cropY == other.raster.cropY && renderScale == other.renderScale &&
                   routingSignature == other.routingSignature && mapping == other.mapping &&
                   placement == other.placement && compositesFilterOnly == other.compositesFilterOnly &&
                   opacity == other.opacity && tint == other.tint;
        }
    };
    struct SharedOffscreenCandidate {
        SharedOffscreenKey key;
        size_t node = noNode;
    };
    std::vector<SharedOffscreenCandidate> sharedCandidates;

    for (size_t node = 0; node < count; ++node) {
        const auto &layer = scene_.layers()[node];
        std::shared_ptr<RenderContext> context = contexts_[node];
        if (!context || isUnsupported(layer)) {
            continue;
        }
        const auto &composition = compositionNodes[node];
        if (!composition.live || (!culledNodes_.empty() && culledNodes_[node])) {
            contexts_[node] = nullptr;
            continue;
        }
        std::shared_ptr<RenderContext> local = std::make_shared<RenderContext>(*context);
        if (composition.projected) {
            local->mapping = {};
            local->clipRect.reset();
            local->targetBounds.reset();
        }
        if (auto cached = reuseRaster(node, *local)) {
            if (composition.projected) {
                cachedProjectionBases_[node] = std::move(cached);
            } else {
                cachedRasters_[node] = std::move(cached);
            }
            continue;
        }
        const Rect &boundingBox = layerBounds_.at(context->instance).boundingBox;
        if (!scene_.failed(node) && !hasUnbuiltVibrantFilter(*layer) && !composition.projected &&
            !subtreeNeedsTransparentSource[node]) {
            if (windowsBackdrop(*layer, *local) && !subtreeHasExternalConsumer(node)) {
                const bool drawsMesh = scene_.nodes()[node].drawsBackdropMesh;
                const Rect covered = drawsMesh ? backdropMeshFrame(node, boundingBox, local->mapping)
                                               : local->mapping.apply(boundingBox);
                const auto visible = local->visibleBounds();
                const auto shown = visible ? intersection(covered, *visible) : std::nullopt;
                if (visible && !(shown && shown->size.width > 0 && shown->size.height > 0)) {
                    contexts_[node] = nullptr;
                    continue;
                }
            } else if ((composition.route == RenderRoute::Offscreen || composition.route == RenderRoute::Field) &&
                       !composition.containsBackdrop && !composition.meshed && resultIsReadOnlyInPlace(node) &&
                       !subtreeHasExternalConsumer(node) && !boundsDrawNothing(boundingBox)) {
                if (const auto visible = local->visibleBounds()) {
                    const double pad = 2.0 / std::max(local->renderScale, 1.0 / 64.0);
                    const Rect box = insetRect(local->mapping.apply(boundingBox), -pad, -pad);
                    const auto shown = intersection(box, *visible);
                    if (!(shown && shown->size.width > 0 && shown->size.height > 0) && offscreenContextForLayer(node, *local)) {
                        contexts_[node] = nullptr;
                        continue;
                    }
                }
            } else if (composition.route == RenderRoute::Direct && !composition.containsBackdrop && !composition.meshed &&
                       !scene_.nodes()[node].meshed && !scene_.nodes()[node].replaysSource && resultIsReadOnlyInPlace(node) &&
                       !subtreeHasExternalConsumer(node) && !boundsDrawNothing(boundingBox)) {
                if (const auto visible = local->visibleBounds()) {
                    const double pad = 2.0 / std::max(local->renderScale, 1.0 / 64.0);
                    const Rect box = insetRect(local->mapping.apply(boundingBox), -pad, -pad);
                    const auto shown = intersection(box, *visible);
                    if (!(shown && shown->size.width > 0 && shown->size.height > 0)) {
                        contexts_[node] = nullptr;
                        continue;
                    }
                }
            }
        }
        if (composition.rastersOffscreen()) {
            if (boundsDrawNothing(boundingBox)) {
                continue;
            }
            const auto inheritedTint = local->tint;
            const RasterRect raster = offscreenRaster(layer, boundingBox, *local);
            local = offscreenContextForLayer(node, *local);
            if (!local) {
                continue;
            }
            // The fold's color reaches the subtree when the layer's chain draws it with no group surface.
            if (!layer->filters().empty()) {
                const auto &chain = layerFilterChain(node);
                const auto fold = foldedColor(chain);
                if (foldsIntoSubtree(scene_.opacity(node), chain, fold, inheritedTint)) {
                    applyFoldedColor(*local, fold);
                }
            }
            const auto &cacheState = scene_.rasterCacheState(node);
            if (scene_.instanceCount(layer.get()) > 1 && cacheState.eligible && raster.valid &&
                !composition.projected && !composition.deferredComposite && !composition.containsBackdrop &&
                !scene_.failed(node) && !hasUnbuiltVibrantFilter(*layer) && !scene_.nodes()[node].hasImageShadow &&
                !scene_.nodes()[node].hasMask && !dynamic_cast<const SDFLayer *>(layer.get()) &&
                !subtreeHasExternalConsumer(node) && !hasExternalFilterInput(node)) {
                const SharedOffscreenKey key{
                    layer.get(),
                    cacheState.revision,
                    raster,
                    local->renderScale,
                    cacheState.routingSignature,
                    local->mapping,
                    cacheState.readsTargetPixelGrid ? std::optional(local->targetMapping) : std::nullopt,
                    compositesFilterResultOnly(node),
                    local->opacity,
                    local->tint,
                };
                bool matched = false;
                for (const auto &candidate : sharedCandidates) {
                    if (candidate.key == key && execRank[candidate.node] < execRank[node]) {
                        sharedOffscreenSource_[node] = candidate.node;
                        hasSharedOffscreenConsumers_[candidate.node] = true;
                        matched = true;
                        break;
                    }
                }
                if (matched) {
                    continue;
                }
                sharedCandidates.push_back({key, node});
            }
        } else {
            local->opacity *= scene_.opacity(node);
            if (!layer->filters().empty()) {
                applyFoldedColor(*local, foldedColor(layerFilterChain(node)));
            }
            local->clipToLayer(*layer, scene_.appliesRoundedClipAfterContents(node));
        }
        for (auto child : composition.children) {
            if (!culledNodes_.empty() && culledNodes_[child]) {
                continue;
            }
            std::shared_ptr<RenderContext> childContext = std::make_shared<RenderContext>(*local);
            childContext->instance = child;
            childContext->mapping = sublayerMapping(local->mapping, child);
            contexts_[child] = childContext;
        }
        // The mask is laid out over the layer's raster (a masked layer is always drawn into one).
        if (composition.mask != noNode && composition.rastersOffscreen()) {
            contexts_[composition.mask] = maskContextForLayer(node, *local);
        }
    }
    pruneUnconsumedContexts();
}

void FrameBuilder::pruneUnconsumedContexts() {
    const size_t count = scene_.layers().size();
    if (count == 0 || contexts_.size() < count) {
        return;
    }
    const auto &compositionNodes = scene_.composition().nodes;
    const auto isLive = [&](size_t node) {
        return node < count && contexts_[node] != nullptr &&
               (culledNodes_.empty() || (node < culledNodes_.size() && !culledNodes_[node]));
    };

    std::unordered_set<const Layer *> namedFilterSources;
    std::vector<std::vector<size_t>> consumerSources(count);
    for (const auto &binding : scene_.filterSources()) {
        if (binding.source) {
            namedFilterSources.insert(binding.source.get());
        }
        if (binding.consumerNode == noNode || binding.consumerNode >= count) {
            continue;
        }
        const auto source = scene_.resolveSource(binding.source, binding.consumerNode);
        if (source != noNode && source < count) {
            consumerSources[binding.consumerNode].push_back(source);
        }
    }
    for (const auto &use : scene_.outputUses()) {
        if (use.consumer < count && use.source < count) {
            consumerSources[use.consumer].push_back(use.source);
        }
    }
    for (const NodeID node : scene_.fieldAndPortalNodes()) {
        if (!scene_.nodes()[node].replaysSource) {
            continue;
        }
        const auto *portal = static_cast<const PortalLayer *>(scene_.layers()[node].get());
        const NodeID parent = scene_.parentNode(node);
        const auto source = portal->sourceLayer();
        if (parent == noNode || parent >= count || !source) {
            continue;
        }
        const auto *copy = dynamic_cast<const SDFLayer *>(scene_.layers()[parent].get());
        const auto *sourceField = dynamic_cast<const SDFLayer *>(source->superlayer());
        if (!copy || !sourceField) {
            continue;
        }
        const NodeID resolvedSource = scene_.resolveSource(source, node);
        const NodeID sourceFieldNode = resolvedSource != noNode ? scene_.parentNode(resolvedSource) : noNode;
        if (sourceFieldNode != noNode && sourceFieldNode < count) {
            consumerSources[parent].push_back(sourceFieldNode);
        }
    }

    const auto childCompositesVisiblyInParent = [&](size_t child) {
        if (!scene_.compositesInParent(child)) {
            return false;
        }
        const auto &childLayer = scene_.layers()[child];
        if (const auto *field = dynamic_cast<const SDFLayer *>(childLayer.get())) {
            if (childLayer->filters().empty() && std::holds_alternative<SDFOutputEffect>(field->effect()) &&
                !scene_.failed(child) && namedFilterSources.contains(childLayer.get())) {
                return false;
            }
        }
        const auto &childComposition = compositionNodes[child];
        if (childComposition.route == RenderRoute::Backdrop && !childComposition.projected &&
            !dynamic_cast<const SDFLayer *>(childLayer.get()) && !scene_.failed(child) &&
            !hasUnbuiltVibrantFilter(*childLayer) && !needsTransparentSource(childLayer->compositingMode()) &&
            contexts_[child]) {
            bool childContainsBackdrop = false;
            for (const auto nested : childComposition.children) {
                if (nested < count && compositionNodes[nested].live && compositionNodes[nested].containsBackdrop) {
                    childContainsBackdrop = true;
                }
            }
            if (!childContainsBackdrop && child < layerBounds_.size()) {
                const auto &childContext = *contexts_[child];
                const bool drawsMesh = scene_.nodes()[child].drawsBackdropMesh;
                const Rect covered = drawsMesh ? backdropMeshFrame(child, layerBounds_[child].boundingBox, childContext.mapping)
                                               : childContext.mapping.apply(layerBounds_[child].boundingBox);
                const auto visible = childContext.visibleBounds();
                const auto shown = visible ? intersection(covered, *visible) : std::nullopt;
                if (visible && !(shown && shown->size.width > 0 && shown->size.height > 0)) {
                    return false;
                }
            }
        }
        return true;
    };

    std::vector<bool> needed(count, false);
    std::vector<size_t> stack;
    stack.reserve(count);
    const auto markNeeded = [&](size_t node) {
        if (isLive(node) && !needed[node]) {
            needed[node] = true;
            stack.push_back(node);
        }
    };
    markNeeded(0);
    for (const auto &use : scene_.outputUses()) {
        if (use.output && use.output->updateMode() == LayerOutputUpdateMode::Manual && use.source < count) {
            markNeeded(use.source);
        }
    }

    while (!stack.empty()) {
        const size_t node = stack.back();
        stack.pop_back();
        const auto &entry = compositionNodes[node];
        for (const auto child : entry.children) {
            if (child < count && childCompositesVisiblyInParent(child)) {
                markNeeded(child);
            }
        }
        if (entry.mask != noNode && entry.mask < count) {
            markNeeded(entry.mask);
        }
        for (const auto source : consumerSources[node]) {
            markNeeded(source);
        }
        if (node < sharedOffscreenSource_.size() && sharedOffscreenSource_[node] != noNode) {
            markNeeded(sharedOffscreenSource_[node]);
        }
        if (entry.route == RenderRoute::Backdrop || entry.deferredComposite) {
            for (auto ancestor = scene_.parentNode(node); ancestor != noNode && ancestor < count;
                 ancestor = scene_.parentNode(ancestor)) {
                markNeeded(ancestor);
                const auto &ancestorEntry = compositionNodes[ancestor];
                if (ancestorEntry.rastersOffscreen() && !ancestorEntry.deferredComposite &&
                    ancestorEntry.route != RenderRoute::Backdrop) {
                    break;
                }
            }
        }
    }

    for (size_t node = 0; node < count; ++node) {
        if (!needed[node]) {
            contexts_[node] = nullptr;
            if (node < cachedRasters_.size()) {
                cachedRasters_[node] = nullptr;
            }
            if (node < cachedProjectionBases_.size()) {
                cachedProjectionBases_[node] = nullptr;
            }
            if (!culledNodes_.empty() && node < culledNodes_.size()) {
                culledNodes_[node] = true;
            }
        }
    }
}

ContentList FrameBuilder::renderContentsForLayer(size_t node, FrameTraversalBackend &backend) {
    const auto &layer = scene_.layers()[node];
    const RenderContext &context = *contexts_[node];
    if (scene_.failed(context.instance)) {
        auto error = std::make_shared<RenderContent>();
        error->layer = layer;
        error->surface = backend.errorSurface();
        error->frame = context.mapping.apply(layer->bounds());
        error->atlasRect = error->sampleRect = Rect{0, 0, 1, 1};
        error->encoding = colorEncoding();
        error->state = RenderState::Failed;
        if (const auto *field = dynamic_cast<SDFLayer *>(layer.get());
            field && layer->filters().empty() && std::holds_alternative<SDFOutputEffect>(field->effect())) {
            error->encoding = fieldEncoding();
        }
        error->opacity = 1;
        return {error};
    }
    if (hasUnbuiltVibrantFilter(*layer)) {
        reportOnceForLayer(
            layer,
            LayerDiagnosticUnbuiltVibrantFilter,
            "has a vibrant color matrix among other filters, which is not built; it draws nothing"
        );
        return {};
    }
    const AttributionScope attribution(recorder_, scene_.passReason(context.instance), layer.get());
    ContentList contents = scene_.composition().nodes[context.instance].projected
        ? renderProjectedLayer(context.instance, context, backend)
        : renderUntransformedLayer(context.instance, context, backend);
    if (needsTransparentSource(layer->compositingMode())) {
        contents = withTransparentSourceClip(std::move(contents), *layer, context);
    }
    return contents;
}

ContentList FrameBuilder::renderUntransformedLayer(size_t node, const RenderContext &context, FrameTraversalBackend &backend) {
    const auto &layer = scene_.layers()[node];
    if (isUnsupported(layer)) {
        return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
    }
    const double effectiveOpacity = context.opacity * scene_.opacity(node);
    const auto &composition = scene_.composition().nodes[context.instance];
    if (composition.route == RenderRoute::Backdrop) {
        return renderBackdropLayer(context.instance, effectiveOpacity, context, backend);
    }
    if (composition.rastersOffscreen()) {
        return renderOffscreenLayer(context.instance, effectiveOpacity, context, backend);
    }
    return renderDirectLayer(context.instance, effectiveOpacity, context, backend);
}

ContentList FrameBuilder::renderDirectLayer(size_t node, double effectiveOpacity, const RenderContext &context, FrameTraversalBackend &backend) {
    const auto &layer = scene_.layers()[node];
    const auto &draw = scene_.nodes()[node];
    if (!draw.hasContent && !draw.drawsOutput && !draw.hasGradient && !draw.hasShadow && !draw.clipsRoundedBounds) {
        // Child contexts already carry this container's clip, opacity and folded color.
        ContentList children;
        appendSublayerContents(node, children);
        return children;
    }
    RenderContext layerContext = context;
    layerContext.opacity = effectiveOpacity;
    // A first diagonal color matrix or multiply folds into the layer node's draw color, which its
    // draws and its sublayers' inherit.
    if (!layer->filters().empty()) {
        applyFoldedColor(layerContext, foldedColor(layerFilterChain(context.instance)));
    }
    layerContext.clipToLayer(*layer, scene_.appliesRoundedClipAfterContents(context.instance));

    ContentList contents;
    appendShadowContents(node, layerContext, contents, false, backend);
    const size_t backgroundBegin = contents.size();
    appendBackgroundContents(layerContext.instance, contents);
    appendGradientContents(node, layerContext, contents, backend);
    const size_t backgroundEnd = contents.size();
    auto ownContent = ownContentForLayer(node, layerContext, backend);
    if (ownContent) {
        if (ownContent->state == RenderState::Failed) {
            scene_.markRasterCacheIneligible(context.instance);
        }
        contents.push_back(ownContent);
    }
    appendSublayerContents(layerContext.instance, contents);
    appendShadowContents(node, layerContext, contents, true, backend);
    if (layer->clipToBounds() && layer->hasRoundedCorners()) {
        contents = clipEntriesToRoundedBounds(
            node, std::move(contents), backgroundBegin, backgroundEnd, context, backend.supportsProgrammableBlending()
        );
    }
    const CompositingMode mode = layer->compositingMode();
    if (mode != CompositingMode::SourceOver) {
        if (contents.empty() && needsTransparentSource(mode)) {
            if (const auto clip = context.visibleBounds()) {
                auto clear = std::make_shared<RenderContent>();
                clear->layer = layer;
                clear->frame = *clip;
                clear->solidColor = std::array<double, 4>{0, 0, 0, 0};
                clear->opacity = 1;
                clear->compositingMode = mode;
                clear->encoding = colorEncoding();
                clear->state = RenderState::Ready;
                contents.push_back(std::move(clear));
            }
        } else {
            for (auto &entry : contents) {
                if (entry && entry->state != RenderState::Failed && entry->encoding.kind == RenderContentKind::Color) {
                    entry = std::make_shared<RenderContent>(*entry);
                    entry->compositingMode = mode;
                }
            }
        }
    }
    return contents;
}

void FrameBuilder::appendBackgroundContents(size_t node, ContentList &contents) {
    // The background layer is the layer's first child in the composition (`SceneSnapshot`); its
    // contents go under the layer's own content.
    // Taking them here leaves nothing for `appendSublayerContents` to append again.
    const auto &layer = scene_.layers()[node];
    const auto &background = layer->backgroundLayer();
    const auto &children = scene_.composition().nodes[node].children;
    if (!background || children.empty() || scene_.layers()[children.front()] != background) {
        return;
    }
    const auto child = children.front();
    auto &backgroundContents = results_[child];
    for (const auto &entry : backgroundContents) {
        scene_.inheritRasterCacheEligibility(node, child, entry->state == RenderState::Failed);
    }
    for (auto entry : backgroundContents) {
        if (!scene_.compositesInParent(child)) {
            entry = std::make_shared<RenderContent>(*entry);
            entry->compositesInParent = false;
        }
        contents.push_back(entry);
    }
    backgroundContents.clear();
}

void FrameBuilder::appendSublayerContents(size_t node, ContentList &contents) {
    const auto &composition = scene_.composition().nodes[node];
    for (auto child : composition.children) {
        auto &sublayerContents = results_[child];
        for (const auto &entry : sublayerContents) {
            scene_.inheritRasterCacheEligibility(node, child, entry->state == RenderState::Failed);
        }
        if (contents.empty() && scene_.compositesInParent(child)) {
            contents.swap(sublayerContents);
            continue;
        }
        for (auto &entry : sublayerContents) {
            if (!scene_.compositesInParent(child)) {
                entry = std::make_shared<RenderContent>(*entry);
                entry->compositesInParent = false;
            }
            contents.push_back(std::move(entry));
        }
        sublayerContents.clear();
    }
}

std::optional<OffscreenLayer> FrameBuilder::prepareOffscreenLayer(
    size_t node,
    const RenderContext &context,
    FrameTraversalBackend &backend,
    bool &failed
) {
    failed = false;
    const auto &layer = scene_.layers()[node];
    const Rect &boundingBox = layerBounds_.at(context.instance).boundingBox;
    if (boundsDrawNothing(boundingBox)) {
        return std::nullopt;
    }
    // Grid alignment: the offscreen raster rect is the parent-space pixel rect of the bounding box,
    // rounded outward to integers, or a window of it, so the child grid coincides with the parent grid.
    const RasterRect raster = offscreenRaster(layer, boundingBox, context);
    std::shared_ptr<RenderContext> childContext = raster.valid ? offscreenContextForLayer(node, context) : nullptr;
    if (!childContext) {
        failed = true;
        return std::nullopt;
    }
    ContentList children;
    appendShadowContents(node, *childContext, children, false, backend);
    appendBackgroundContents(childContext->instance, children);
    appendGradientContents(node, *childContext, children, backend);
    auto ownContent = ownContentForLayer(node, *childContext, backend);
    if (ownContent) {
        if (ownContent->state == RenderState::Failed) {
            scene_.markRasterCacheIneligible(context.instance);
        }
        children.push_back(ownContent);
    }
    appendSublayerContents(childContext->instance, children);
    appendShadowContents(node, *childContext, children, true, backend);
    if (context.frameMetrics) {
        context.frameMetrics->offscreenGroups += 1;
        context.frameMetrics->offscreenPixels += (uint64_t)raster.pixelWidth * (uint64_t)raster.pixelHeight;
    }
    return OffscreenLayer{raster, std::move(childContext), std::move(children)};
}

std::shared_ptr<RenderContent> FrameBuilder::ownContentForLayer(size_t node, const RenderContext &context, FrameTraversalBackend &backend) {
    const auto &layer = scene_.layers()[node];
    const LayerFrameBounds &bounds = layerBounds_.at(node);
    if (scene_.nodes()[node].drawsOutput) {
        const auto model = std::static_pointer_cast<LayerOutputContent>(layer->content());
        auto reference = std::make_shared<RenderContent>();
        reference->layer = layer;
        reference->frame = context.mapping.apply(bounds.contentRect);
        reference->opacity = context.opacity;
        reference->tint = context.tint;
        reference->referencedOutput = model->output();
        reference->state = RenderState::Ready;
        reference->encoding = colorEncoding();
        if (auto resolved = resolvedOutput(reference, rendererIdentity_, [&] { return backend.errorSurface(); })) {
            return resolved;
        }
        return reference;
    }

    if (isNullRect(bounds.contentRect)) {
        return nullptr;
    }
    const LayerContentSource source = contentSource(node, backend.contents());
    if (!source.exists) {
        return nullptr;
    }
    const ContentEncoding sourceEncoding = colorEncoding();
    if (source.failed) {
        return renderStateEntry(layer, RenderState::Failed, sourceEncoding);
    }
    const double renderScale = context.renderScale;
    Rect atlasRect{0, 0, 1, 1};
    Rect sampleRect = atlasRect;
    Rect contentFrame = bounds.contentRect;
    ContentEncoding encoding = colorEncoding();
    SurfaceRef surface = source.surface;
    // The standalone texture's mipmaps; a slot of an atlas is never mipmapped.
    const bool mipmapped = !source.atlasSlot && surface && surface->description().mipmapLevelCount > 1;
    SurfaceID opaqueSurface;
    if (source.atlasSlot) {
        const size_t textureWidth = surface->description().allocatedWidth;
        const size_t textureHeight = surface->description().allocatedHeight;
        const Rect &slotRect = source.slotRect;
        const Size &contentSize = source.slotContentSize;
        encoding = source.encoding;
        if (!source.window && source.encoding.kind == RenderContentKind::Color && source.rendersOpaque) {
            opaqueSurface = surface->id();
        }
        atlasRect = {slotRect.origin.x / textureWidth, slotRect.origin.y / textureHeight,
            contentSize.width / textureWidth, contentSize.height / textureHeight};
        sampleRect = {slotRect.origin.x / textureWidth, slotRect.origin.y / textureHeight,
            slotRect.size.width / textureWidth, slotRect.size.height / textureHeight};
        if (source.window) {
            // The texture holds the raster pixels of `window`: it is drawn over the part of the
            // content rect those pixels fill.
            const Rect &window = *source.window;
            const Rect contentRect = context.mapping.apply(bounds.contentRect);
            const auto needed = contentRegionForDraw(contentRect, {contentSize.width, contentSize.height}, context.visibleBounds());
            if (needed && !windowCovers(window, *needed)) {
                contentWindowGate_.report(DiagnosticLevel::Error, "Renderer", diagnostics::message(
                    "a content window of ", (long long)window.size.width, "x", (long long)window.size.height,
                    " px does not cover a draw; the uncovered part is not drawn"
                ));
            }
            const double x0 = window.origin.x;
            const double y0 = window.origin.y;
            const double x1 = std::min(window.origin.x + window.size.width, contentSize.width);
            const double y1 = std::min(window.origin.y + window.size.height, contentSize.height);
            if (!(x1 > x0) || !(y1 > y0)) {
                return nullptr;
            }
            const double pointsPerPixelX = bounds.contentRect.size.width / contentSize.width;
            const double pointsPerPixelY = bounds.contentRect.size.height / contentSize.height;
            contentFrame = {bounds.contentRect.origin.x + x0 * pointsPerPixelX, bounds.contentRect.origin.y + y0 * pointsPerPixelY,
                (x1 - x0) * pointsPerPixelX, (y1 - y0) * pointsPerPixelY};
            atlasRect = {0, 0, (x1 - x0) / textureWidth, (y1 - y0) / textureHeight};
            sampleRect = {0, 0, window.size.width / textureWidth, window.size.height / textureHeight};
        }
    }
    // An encoded content's pooled surface may be larger than the texels its task drew
    // (`prepareEncodedContent`): the entry samples those texels only.
    const EncodedContentSurface *encodedSurface = nullptr;
    if (!source.atlasSlot && surface) {
        const auto found = encodedContents_.find(layer.get());
        if (found != encodedContents_.end() && found->second.surface == surface) {
            encodedSurface = &found->second;
            const auto &description = surface->description();
            atlasRect = {0, 0, double(encodedSurface->width) / double(description.allocatedWidth),
                double(encodedSurface->height) / double(description.allocatedHeight)};
            sampleRect = atlasRect;
        }
    }

    Rect frame = context.mapping.apply(contentFrame);
    const PreparedContent *prepared = node < preparedContents_.size() ? &preparedContents_[node] : nullptr;
    const uint8_t edgeMask = prepared ? prepared->edgeMask : (layer->allowsEdgeAntialiasing() ? layer->edgeAntialiasingMask() : 0);
    const Rect exactFrame = frame;
    if (edgeMask != 0 && frame.size.width > 0 && frame.size.height > 0) {
        double x0 = rectMinX(frame);
        double y0 = rectMinY(frame);
        double x1 = rectMaxX(frame);
        double y1 = rectMaxY(frame);
        if (edgeMask & EdgeAntialiasingMinXEdge) {
            x0 = std::floor(x0 * renderScale) / renderScale;
        }
        if (edgeMask & EdgeAntialiasingMaxXEdge) {
            x1 = std::ceil(x1 * renderScale) / renderScale;
        }
        if (edgeMask & EdgeAntialiasingMinYEdge) {
            y0 = std::floor(y0 * renderScale) / renderScale;
        }
        if (edgeMask & EdgeAntialiasingMaxYEdge) {
            y1 = std::ceil(y1 * renderScale) / renderScale;
        }
        const double uvPerPointX = atlasRect.size.width / frame.size.width;
        const double uvPerPointY = atlasRect.size.height / frame.size.height;
        atlasRect = {atlasRect.origin.x + (x0 - rectMinX(frame)) * uvPerPointX,
            atlasRect.origin.y + (y0 - rectMinY(frame)) * uvPerPointY,
            (x1 - x0) * uvPerPointX, (y1 - y0) * uvPerPointY};
        frame = {x0, y0, x1 - x0, y1 - y0};
    }
    if (!cropRenderContent(frame, atlasRect, context.clipRect ? cropBounds(*context.clipRect) : std::nullopt)) {
        return nullptr;
    }
    std::array<float, 4> edgeCoverage{-1.0f, -1.0f, -1.0f, -1.0f};
    if (edgeMask != 0) {
        // An edge a clip cut away is not the content's edge any more.
        const auto inset = [](uint8_t bit, uint8_t mask, double distance) {
            return (mask & bit) && distance >= 0 ? (float)distance : -1.0f;
        };
        edgeCoverage = {
            inset(EdgeAntialiasingMinXEdge, edgeMask, rectMinX(exactFrame) - rectMinX(frame)),
            inset(EdgeAntialiasingMinYEdge, edgeMask, rectMinY(exactFrame) - rectMinY(frame)),
            inset(EdgeAntialiasingMaxXEdge, edgeMask, rectMaxX(frame) - rectMaxX(exactFrame)),
            inset(EdgeAntialiasingMaxYEdge, edgeMask, rectMaxY(frame) - rectMaxY(exactFrame)),
        };
    }

    auto renderContent = std::make_shared<RenderContent>();
    renderContent->layer = layer;
    renderContent->surface = surface;
    renderContent->solidColor = source.solidColor;
    renderContent->frame = frame;
    renderContent->opacity = context.opacity;
    renderContent->tint = context.tint;
    renderContent->atlasRect = atlasRect;
    renderContent->sampleRect = sampleRect;
    renderContent->encoding = encoding;
    renderContent->mipmapped = mipmapped;
    renderContent->minificationFilter = prepared ? prepared->minification : layer->minificationFilter();
    renderContent->magnificationFilter = prepared ? prepared->magnification : layer->magnificationFilter();
    renderContent->edgeCoverage = edgeCoverage;
    renderContent->opaqueSurface = opaqueSurface;
    if (encodedSurface) {
        // The content's channels.
        renderContent->colorMatrixDraw = encodedSurface->colorMatrixDraw;
    }
    return renderContent;
}

bool FrameBuilder::drawsIntoFrameTarget(size_t node) const {
    const auto &nodes = scene_.composition().nodes;
    for (auto current = node; current != noNode; current = scene_.parentNode(current)) {
        if (current >= nodes.size()) {
            return false;
        }
        const auto &composition = nodes[current];
        if (composition.rastersOffscreen() || composition.projected) {
            return false;
        }
    }
    return true;
}

bool FrameBuilder::subtreeHasConsumers(size_t node) const {
    const auto &nodes = scene_.composition().nodes;
    std::unordered_set<size_t> inside;
    std::vector<size_t> pending{node};
    while (!pending.empty()) {
        const size_t current = pending.back();
        pending.pop_back();
        if (current >= nodes.size() || !inside.insert(current).second) {
            continue;
        }
        pending.insert(pending.end(), nodes[current].children.begin(), nodes[current].children.end());
    }
    for (const auto &use : scene_.outputUses()) {
        if (inside.count(use.source) && !inside.count(use.consumer)) {
            return true;
        }
    }
    for (const auto &binding : scene_.filterSources()) {
        if (binding.consumerNode == noNode || inside.count(binding.consumerNode)) {
            continue;
        }
        const auto source = scene_.resolveSource(binding.source, binding.consumerNode);
        if (source != noNode && inside.count(source)) {
            return true;
        }
    }
    return false;
}

} // namespace ipr::rendering
