//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/SceneSnapshot.h"
#include "Rendering/BackdropCapture.h"
#include "Rendering/ContextMapping.h"
#include "Rendering/FilterNode.h"
#include "Rendering/SceneCommit.h"
#include "Rendering/LayerGeometry.h"
#include "Rendering/MeshDraw.h"
#include "Rendering/RenderContentGeometry.h"
#include "Rendering/RectGeometry.h"
#include "Rendering/SDFState.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/Filter.h"
#include "Scene/GradientLayer.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include <typeinfo>
#include "Scene/SDFLayer.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/PortalLayer.h"
#include "Scene/BackdropLayer.h"
#include "Diagnostics/Diagnostics.h"
#include "Rendering/RenderDependencies.h"
#include <algorithm>
#include <atomic>
#include <functional>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <tuple>
#include <string>
#include <unordered_set>

namespace ipr::rendering {

namespace {

template <class T> NodeID firstChangedNode(const std::vector<T> &previous, const std::vector<T> &current) {
    if (previous.size() != current.size()) {
        return 0;
    }
    const auto first = std::mismatch(previous.begin(), previous.end(), current.begin()).first;
    return first == previous.end() ? noNode : static_cast<NodeID>(first - previous.begin());
}

// Clamps opacity to [0, 1] and rounds to an 8-bit normalized byte.
uint8_t renderOpacityByte(double opacity) {
    const float value = std::clamp(static_cast<float>(opacity), 0.0f, 1.0f);
    return static_cast<uint8_t>(static_cast<float>(value * 255.0f) + 0.5f);
}

bool sdfContainerTransformIsAffine(const Transform3D &transform) {
    return transform.isAffine();
}

// Determines whether a plain layer can serve as a direct SDF container without isolating into an
// intermediate raster surface.
bool sdfLayerIsContainerable(const Layer &layer) {
    if (typeid(layer) != typeid(Layer) || layer.content() || layer.backgroundColor().alpha > 0 ||
        renderOpacityByte(layer.shadowOpacity()) != 0 ||
        (renderOpacityByte(layer.opacity()) != 0 && renderOpacityByte(layer.opacity()) != 255) ||
        !layer.filters().empty() || layer.isolatesCompositing() || layer.mask() ||
        layer.compositingMode() != CompositingMode::SourceOver ||
        !sdfContainerTransformIsAffine(layer.geometryTransform()) ||
        (layer.clipToBounds() && layer.hasRoundedCorners())) {
        return false;
    }
    for (const auto &child : layer.sublayers()) {
        if (sdfLayerIsContainerable(*child) || child->compositingMode() != CompositingMode::SourceOver ||
            !sdfContainerTransformIsAffine(child->geometryTransform())) {
            return false;
        }
        if (layer.clipToBounds()) {
            if (child->geometryTransform() != Transform3D{}) {
                return false;
            }
            const auto bounds = layer.bounds();
            const auto size = child->bounds().size;
            const auto position = child->position();
            const auto anchor = child->anchorPoint();
            const Point origin{position.x - size.width * anchor.x, position.y - size.height * anchor.y};
            if (bounds.size.width <= 0 || bounds.size.height <= 0 || size.width < 0 || size.height < 0 ||
                origin.x < bounds.origin.x || origin.y < bounds.origin.y ||
                origin.x + size.width > bounds.origin.x + bounds.size.width ||
                origin.y + size.height > bounds.origin.y + bounds.size.height) {
                return false;
            }
        }
    }
    return true;
}

bool sdfChildIsFilterSource(const Layer &parent, const Layer &child) {
    for (const auto &filter : parent.filters()) {
        for (const auto &source : filter->sourceLayers()) {
            if (source.get() == &child) {
                return true;
            }
        }
    }
    return false;
}

unsigned sdfPreparedChildCount(const Layer &layer) {
    if (renderOpacityByte(layer.opacity()) == 0 || !layer.compositesInParent()) {
        return 0;
    }
    if (dynamic_cast<const SDFElementLayer *>(&layer)) {
        return layer.bounds().size.width > 0 && layer.bounds().size.height > 0 ? 1 : 0;
    }
    unsigned children = 0;
    for (const auto &child : layer.sublayers()) {
        if (!sdfChildIsFilterSource(layer, *child)) {
            children += sdfPreparedChildCount(*child);
        }
    }
    const bool drawsContent = layer.content() || layer.backgroundColor().alpha > 0;
    if (!drawsContent && children == 0) {
        return 0;
    }
    return sdfLayerIsContainerable(layer) ? children : 1;
}

} // namespace

bool SceneSnapshot::retainsSDFEffectForOpacity(NodeID node) const {
    const auto *field = dynamic_cast<const SDFLayer *>(layers_[node].get());
    if (!field || std::holds_alternative<SDFOutputEffect>(field->effect())) {
        return false;
    }
    bool translucent = renderOpacityByte(opacity(node)) != 255;
    for (NodeID parent = nodes_[node].parent; parent != noNode; parent = nodes_[parent].parent) {
        if (composition_.nodes[parent].rastersOffscreen()) {
            break;
        }
        translucent = translucent || renderOpacityByte(opacity(parent)) != 255;
    }
    if (!translucent) {
        return false;
    }
    unsigned children = 0;
    for (const auto &child : field->sublayers()) {
        if (!sdfChildIsFilterSource(*field, *child)) {
            children += sdfPreparedChildCount(*child);
        }
    }
    return children > 1;
}

bool SceneSnapshot::retainsSDFEffect(NodeID node) const {
    if (!layers_[node]->filters().empty() || composition_.nodes[node].projected ||
        retainsSDFEffectForOpacity(node)) {
        return true;
    }
    for (const auto &use : outputUses_) {
        if (use.source == node) {
            return true;
        }
    }
    for (const auto &binding : filterSources_) {
        if (binding.source == layers_[node]) {
            return true;
        }
    }
    return false;
}

bool SceneSnapshot::drawsSDFEffectInDestination(NodeID node) const {
    const auto *sdf = dynamic_cast<const SDFLayer *>(layers_[node].get());
    return sdf && !std::holds_alternative<SDFOutputEffect>(sdf->effect()) && !retainsSDFEffect(node);
}

bool SceneSnapshot::appliesRoundedClipAfterContents(NodeID node) const {
    const auto &input = nodes_[node];
    const auto &composition = composition_.nodes[node];
    if (!input.bracketsRoundedClip || input.drawsOwnRoundedShapes || composition.route != RenderRoute::Direct ||
        composition.projected ||
        input.hasFilters || input.hasRasterizer || input.capturesBackdrop || input.blendsSubtree ||
        input.isolatesCompositing || input.masksCornersInPlace) {
        return false;
    }
    // A background is a synthetic shape owned by its layer rather than a separate render node.
    return input.parent == noNode || children_[input.parent].background != node;
}

namespace {

/// A field referenced by one of `layer`'s filters is consumed as filter input rather than composited
/// as layer content, so its domain does not extend the layer.
bool isFilterField(const Layer &layer, const Layer &child) {
    if (!dynamic_cast<const SDFLayer *>(&child)) {
        return false;
    }
    for (const auto &filter : layer.filters()) {
        for (const auto &source : filter->sourceLayers()) {
            if (source.get() == &child) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

bool SceneSnapshot::canCompositeBackdropFilter(NodeID node) const {
    const auto &layer = layers_[node];
    const auto &composition = composition_.nodes[node];
    const auto &filters = layer->filters();
    const auto *filter = filters.size() == 1 ? filters.front().get() : nullptr;
    // A pointwise stage: one vibrant colour matrix,
    // masked or not, reads only the destination pixel under it; its entry's rounded clips are
    // evaluated where it is composited.
    // A layer drawing a vibrant colour matrix over its coverage draws its content and sublayers into
    // the coverage, not over the stage.
    const bool coverage = nodes_[node].drawsVibrantCoverage;
    return !failed_[node] && composition.route == RenderRoute::Backdrop && !composition.hasConsumers &&
           (coverage || !layer->content()) && layer->compositingMode() == CompositingMode::SourceOver &&
           std::none_of(
               composition.children.begin(),
               composition.children.end(),
               [&](NodeID child) {
                   return (!coverage && compositesInParent(child)) ||
                          composition_.nodes[child].containsBackdrop;
               }
           ) &&
           filter && typeid(*filter) == typeid(VibrantColorMatrixFilter);
}

bool SceneSnapshot::readerReachesMaskedCorner(NodeID node, const SceneComposition &composition) const {
    const auto clip = roundedClipOfLayer(*layers_[node], ContextMapping{});
    if (!clip) {
        return false;
    }
    // The container's entries in its own space, as its draw list holds them: what its direct
    // descendants draw themselves, and each other descendant as one entry. An unbounded extent
    // reaches every corner.
    struct Entry {
        std::optional<Rect> extent;
        bool readsDestination = false;
    };
    std::vector<Entry> entries;
    const auto inContainer = [&](NodeID from, ProjectionBounds bounds) -> std::optional<std::optional<Rect>> {
        for (NodeID current = from; current != node; current = nodes_[current].parent) {
            if (current == noNode || bounds.kind == ProjectionBoundsKind::Empty) {
                return std::nullopt;
            }
            // A portal's replay root sits where its replay places it (`replayPlacement`).
            if (const auto &replay = replayPlacements_[current]) {
                const auto &layer = *layers_[current];
                const auto transform = geometryTransform(current);
                if (transform == Transform3D{}) {
                    const auto &size = layer.bounds().size;
                    bounds = {
                        ProjectionBoundsKind::Finite,
                        {replay->position.x - size.width * replay->anchorPoint.x,
                         replay->position.y - size.height * replay->anchorPoint.y,
                         size.width,
                         size.height}
                    };
                } else {
                    bounds =
                        projectedBounds(bounds, projection(transform, anchor(current), position(current)));
                }
            } else if (const auto mesh = drawnMeshTransform(*layers_[current])) {
                const auto &layer = *layers_[current];
                bounds = meshedLayerFrame(
                    *mesh,
                    layer.bounds(),
                    layer.clipToBounds(),
                    bounds,
                    layerToSuperlayer(geometryTransform(current), anchor(current), position(current))
                );
            } else {
                bounds = frameForLayer(*layers_[current], bounds);
            }
        }
        if (bounds.kind == ProjectionBoundsKind::Empty) {
            return std::nullopt;
        }
        return bounds.kind == ProjectionBoundsKind::Unbounded ? std::optional<Rect>{} : std::optional<Rect>{bounds.rect};
    };
    const auto writesOver = [&](NodeID entry) {
        return nodes_[entry].drawsOutput || layers_[entry]->compositingMode() != CompositingMode::SourceOver;
    };
    std::function<void(NodeID)> visit = [&](NodeID current) {
        const auto &routed = composition.nodes[current];
        if (!routed.live || !compositesInParent(current) || routed.route == RenderRoute::Field) {
            return;
        }
        if (routed.rastersOffscreen() || routed.projected) {
            // A backdrop reads the destination; a group that holds one reads its own surface. A group
            // under a blend that needs a transparent source also clears the rest of its clip
            // (`RenderContent::transparentSourceClip`): it reaches every corner.
            if (const auto extent = inContainer(current, geometry_[current].boundingBox)) {
                const bool clearsRest = rendering::needsTransparentSource(layers_[current]->compositingMode());
                entries.push_back({clearsRest ? std::optional<Rect>{} : *extent,
                    routed.route == RenderRoute::Backdrop || writesOver(current)});
            }
            return;
        }
        if (nodes_[current].hasGradient) {
            if (const auto extent = inContainer(current, {ProjectionBoundsKind::Finite, layers_[current]->bounds()})) {
                entries.push_back({*extent, writesOver(current)});
            }
        }
        if (nodes_[current].hasContent) {
            if (const auto extent = inContainer(current, geometry_[current].contentRect)) {
                entries.push_back({*extent, writesOver(current)});
            }
        }
        const auto &children = children_[current];
        if (children.background != noNode) {
            visit(children.background);
        }
        for (const NodeID child : children.sublayers) {
            visit(child);
        }
    };
    if (nodes_[node].hasGradient) {
        entries.push_back({layers_[node]->bounds(), nodes_[node].drawsOutput});
    }
    if (nodes_[node].hasContent && geometry_[node].contentRect.kind != ProjectionBoundsKind::Empty) {
        entries.push_back({geometry_[node].contentRect.kind == ProjectionBoundsKind::Unbounded ? std::optional<Rect>{}
                                                                                                : std::optional<Rect>{geometry_[node].contentRect.rect},
            nodes_[node].drawsOutput});
    }
    const auto &children = children_[node];
    if (children.background != noNode) {
        visit(children.background);
    }
    for (const NodeID child : children.sublayers) {
        visit(child);
    }
    // A corner's square widened by a pixel, as the mask takes it.
    const double pixel = retainedScale_ > 0 ? 1 / retainedScale_ : 1;
    for (size_t corner = 0; corner < 4; ++corner) {
        const auto square = roundedClipCornerSquare(*clip, corner);
        if (!(square.size.width > 0) || !(square.size.height > 0)) {
            continue;
        }
        const Rect region{square.origin.x - pixel, square.origin.y - pixel, square.size.width + 2 * pixel,
            square.size.height + 2 * pixel};
        size_t reaching = 0;
        bool reads = false;
        for (const auto &entry : entries) {
            if (!entry.extent || overlaps(*entry.extent, region)) {
                reaching += 1;
                reads = reads || entry.readsDestination;
            }
        }
        if (reaching >= 2 && reads) {
            return true;
        }
    }
    return false;
}

void SceneSnapshot::admitBackdropMeshes() {
    // IPR routes before its backdrop update, so count members sharing a named group here in the same
    // way `updateBackdrops` joins them; any ungrouped backdrop is alone in its own group.
    using GroupKey = std::tuple<std::string, BackdropGroupNamespace, float>;
    const auto groupKey = [&](NodeID node) -> std::optional<GroupKey> {
        const auto *backdrop = dynamic_cast<const BackdropLayer *>(layers_[node].get());
        if (!backdrop || backdrop->allowsInPlaceFiltering() || !backdrop->groupName() || !joinsBackdropGroups(node)) {
            return std::nullopt;
        }
        return GroupKey{*backdrop->groupName(), backdrop->groupNamespace(), (float)backdrop->scale()};
    };
    std::map<GroupKey, size_t> members;
    bool candidates = false;
    for (NodeID node = 0; node < nodes_.size(); ++node) {
        nodes_[node].drawsBackdropMesh = false;
        nodes_[node].meshed = drawnMeshTransform(*layers_[node]) != nullptr;
        if (!dynamic_cast<const BackdropLayer *>(layers_[node].get()) || !drawsVisibly(node)) {
            continue;
        }
        candidates = candidates || nodes_[node].meshed;
        if (const auto key = groupKey(node)) {
            ++members[*key];
        }
    }
    if (!candidates) {
        return;
    }
    for (NodeID node = 1; node < nodes_.size(); ++node) {
        auto &flags = nodes_[node];
        const Layer &layer = *layers_[node];
        if (!flags.meshed || !dynamic_cast<const BackdropLayer *>(&layer) || !drawsVisibly(node)) {
            continue;
        }
        MeshMatrix toRoot = identityMeshMatrix();
        for (NodeID current = node; current != noNode && current != 0; current = nodes_[current].parent) {
            toRoot = concatMeshMatrices(toRoot, layerToSuperlayer(geometryTransform(current), anchor(current), position(current)));
        }
        const auto key = groupKey(node);
        const size_t count = key ? members[*key] : 1;
        if (!drawsMeshThroughBackdrop(layer, toRoot, count)) {
            continue;
        }
        // Direct backdrop mesh drawing applies only when the backdrop draws no additional content,
        // sublayers, shadow, or non-source-over blend.
        const auto &children = children_[node];
        if (layer.content() || !children.sublayers.empty() || children.background != noNode || children.source != noNode ||
            flags.hasShadow || flags.hasImageShadow || flags.drawsVibrantCoverage ||
            layer.compositingMode() != CompositingMode::SourceOver) {
            continue;
        }
        if (flags.hasMask) {
            bool opaque = true;
            for (NodeID current = node; current != noNode; current = nodes_[current].parent) {
                opaque = opaque && opacity(current) == 1;
            }
            if (opaque && !flags.antialiasesEdges) {
                flags.meshed = false;
            }
            continue;
        }
        flags.drawsBackdropMesh = true;
        flags.meshed = false;
    }
}

void SceneSnapshot::admitOwnRoundedShapes() {
    for (NodeID node = 0; node < nodes_.size(); ++node) {
        auto &input = nodes_[node];
        input.drawsOwnRoundedShapes = false;
        if (!input.clipsRoundedBounds || input.transformClass == TransformClass::Projected ||
            input.replaysSource || input.hasShadow || input.hasImageShadow || input.hasMask || children_[node].source != noNode) {
            continue;
        }
        const auto &layer = *layers_[node];
        const bool drawsSublayer = std::any_of(
            children_[node].sublayers.begin(), children_[node].sublayers.end(), [&](NodeID child) {
                return !isFilterField(layer, *layers_[child]) && compositesInParent(child) && opacity(child) > 0;
            }
        );
        if (drawsSublayer) {
            continue;
        }
        // A background shape that is kept after its color became clear draws nothing.
        const bool drawsBackground = children_[node].background != noNode && layer.backgroundColor().alpha > 0;
        input.drawsOwnRoundedShapes = !input.hasContent || (!drawsBackground && !layer.hasExplicitCornerRadii());
    }
}

// Keeps a sublayer's non-source-over blend scoped inside its superlayer when `allowsGroupBlending`
// is enabled and the superlayer is not already filtered into a surface. A zero-opacity sublayer
// whose blend leaves the destination unchanged (`DestinationOut`) does not force a group, whereas
// `DestinationIn` and `Multiply` still affect the destination. A portal's replay root is checked as
// a sublayer of the portal; a layer's mask does not trigger group blending.
bool SceneSnapshot::drawsBlendingGroup(NodeID node) const {
    const auto &layer = *layers_[node];
    if (!layer.allowsGroupBlending() || nodes_[node].hasFilters) {
        return false;
    }
    const auto blends = [&](NodeID child) {
        if (child == noNode) {
            return false;
        }
        const auto &sublayer = *layers_[child];
        const auto mode = sublayer.compositingMode();
        if (mode == CompositingMode::SourceOver || !sublayer.compositesInParent()) {
            return false;
        }
        return mode != CompositingMode::DestinationOut || renderOpacityByte(opacity(child)) != 0;
    };
    const auto &children = children_[node];
    return blends(children.source) || std::any_of(children.sublayers.begin(), children.sublayers.end(), blends);
}

void SceneSnapshot::admitBlendingGroups() {
    for (NodeID node = 0; node < nodes_.size(); ++node) {
        nodes_[node].groupsBlending = drawsBlendingGroup(node);
    }
}

void SceneSnapshot::admitUnitScaleRestorations() {
    const size_t count = nodes_.size();
    std::vector<double> scaleX(count, 1.0);
    std::vector<double> scaleY(count, 1.0);
    std::vector<bool> rectilinearChain(count, true);
    for (NodeID node = 0; node < count; ++node) {
        auto &flags = nodes_[node];
        flags.restoresUnitScale = false;
        const NodeID parent = flags.parent;
        double sx = 1.0;
        double sy = 1.0;
        bool rectilinear = true;
        if (parent != noNode) {
            sx = scaleX[parent];
            sy = scaleY[parent];
            rectilinear = rectilinearChain[parent];
        }
        if (flags.isMask) {
            scaleX[node] = 1.0;
            scaleY[node] = 1.0;
            rectilinearChain[node] = true;
            continue;
        }
        if (flags.meshed || (flags.transformClass == TransformClass::Projected && !flags.drawsBackdropMesh)) {
            scaleX[node] = 1.0;
            scaleY[node] = 1.0;
            rectilinearChain[node] = true;
            continue;
        }
        if (flags.transformClass == TransformClass::Rectilinear && !flags.drawsBackdropMesh) {
            const Transform3D transform = geometryTransform(node);
            const double nextX = sx * transform.m11;
            const double nextY = sy * transform.m22;
            const bool parentScaled =
                std::fabs(sx - 1.0) > ContextMapping::unitScaleTolerance ||
                std::fabs(sy - 1.0) > ContextMapping::unitScaleTolerance;
            const bool nowUnit =
                std::fabs(nextX - 1.0) <= ContextMapping::unitScaleTolerance &&
                std::fabs(nextY - 1.0) <= ContextMapping::unitScaleTolerance;
            if (rectilinear && parentScaled && nowUnit) {
                flags.restoresUnitScale = true;
                scaleX[node] = 1.0;
                scaleY[node] = 1.0;
                rectilinearChain[node] = true;
                continue;
            }
            scaleX[node] = nextX;
            scaleY[node] = nextY;
            rectilinearChain[node] = rectilinear;
            continue;
        }
        scaleX[node] = sx;
        scaleY[node] = sy;
        rectilinearChain[node] = rectilinear;
    }
}

void SceneSnapshot::admitCornerMasks(const std::vector<SourceBinding> &bindings) {
    // Only a container with a destination reader somewhere beneath it can be admitted.
    const auto canMaskCorners = [&](NodeID node) {
        const auto &input = nodes_[node];
        return input.clipsRoundedBounds && !input.bracketsRoundedClip && !input.drawsOwnRoundedShapes && !input.hasMask;
    };
    std::vector<bool> reads(nodes_.size(), false);
    bool candidates = false;
    for (NodeID node = nodes_.size(); node-- > 0;) {
        nodes_[node].masksCornersInPlace = false;
        reads[node] = reads[node] || nodes_[node].capturesBackdrop || nodes_[node].drawsOutput ||
            layers_[node]->compositingMode() != CompositingMode::SourceOver;
        // A mask is drawn into its own surface: its readers read that surface, not its layer's destination.
        if (nodes_[node].parent != noNode && reads[node] && !nodes_[node].isMask) {
            reads[nodes_[node].parent] = true;
        }
        candidates = candidates || (reads[node] && canMaskCorners(node));
    }
    if (!candidates) {
        return;
    }
    // Drawing a container in place adds its entries to its parent's, which can only send an
    // ancestor offscreen; the admitted set is rechecked under the routing it produces until it is
    // stable.
    std::vector<bool> admitted(nodes_.size(), false);
    for (size_t round = 0; round < 4; ++round) {
        auto adjusted = nodes_;
        for (NodeID node = 0; node < nodes_.size(); ++node) {
            adjusted[node].masksCornersInPlace = admitted[node];
        }
        const auto composition = buildSceneComposition(adjusted, bindings);
        bool changed = false;
        for (NodeID node = 0; node < nodes_.size(); ++node) {
            const bool admits = reads[node] && canMaskCorners(node) &&
                composition.nodes[node].drawnEntries > 1 &&
                readerReachesMaskedCorner(node, composition);
            changed = changed || admits != admitted[node];
            admitted[node] = admits;
        }
        if (!changed) {
            break;
        }
    }
    for (NodeID node = 0; node < nodes_.size(); ++node) {
        nodes_[node].masksCornersInPlace = admitted[node];
    }
}

static std::atomic<int> &sceneVerificationState() {
    static std::atomic<int> state = [] {
        const char *value = std::getenv("IPR_SCENE_VERIFY");
        return value && std::strcmp(value, "1") == 0 ? 1 : 0;
    }();
    return state;
}

bool sceneVerificationEnabled() {
    return sceneVerificationState().load(std::memory_order_relaxed) != 0;
}

void setSceneVerificationEnabled(bool enabled) {
    sceneVerificationState().store(enabled ? 1 : 0, std::memory_order_relaxed);
}

static std::atomic<uint64_t> sceneVerificationFailureCount{0};

uint64_t sceneVerificationFailures() {
    return sceneVerificationFailureCount.load(std::memory_order_relaxed);
}

void recordSceneVerificationFailures(uint64_t count) {
    sceneVerificationFailureCount.fetch_add(count, std::memory_order_relaxed);
}

bool sceneFullRebuildRequested() {
    static const bool requested = [] {
        const char *value = std::getenv("IPR_SCENE_FULL_REBUILD");
        return value && std::strcmp(value, "1") == 0;
    }();
    return requested;
}

static uint8_t changeBit(LayerChange change) {
    return static_cast<uint8_t>(1u << static_cast<unsigned>(change));
}

static bool sameBounds(const ProjectionBounds &a, const ProjectionBounds &b) {
    return a.kind == b.kind && (a.kind == ProjectionBoundsKind::Empty || a.rect == b.rect);
}

void SceneSnapshot::clearNodeTable() {
    recursivePortal_ = false;
    firstAffectedDraws_.clear();
    frameTransforms_.clear();
    nodes_.clear();
    replayRoots_.clear();
    replayPlacements_.clear();
    scopes_.clear();
    failed_.clear();
    unresolvedPortalSources_.clear();
    hasReferences_ = false;
    layers_.clear();
    nodeIDs_.clear();
    filterSources_.clear();
    resolvedSources_.clear();
    children_.clear();
    geometry_.clear();
    walkNodes_.clear();
    walkFailed_.clear();
    walkHasReferences_ = false;
    retainedLayers_.clear();
    instances_.clear();
    outputContentNodes_.clear();
    fieldAndPortalNodes_.clear();
    previousLive_.clear();
    tableRetained_ = false;
}

void SceneSnapshot::beginFrame() {
    clearNodeTable();
    outputUses_.clear();
    sourceHidden_.clear();
    activeLayers_.clear();
    backdropDamage_.clear();
    compositionChanged_ = false;
}

void SceneSnapshot::beginIncrementalFrame() {
    if (composition_.valid) {
        previousLive_.resize(composition_.nodes.size());
        for (size_t index = 0; index < composition_.nodes.size(); ++index) {
            previousLive_[index] = composition_.nodes[index].live;
        }
    } else {
        previousLive_.clear();
    }
    outputUses_.clear();
    sourceHidden_.clear();
    activeLayers_.clear();
    backdropDamage_.clear();
    compositionChanged_ = false;
}

void SceneSnapshot::releaseFrame() {
    outputUses_.clear();
    filterSources_.clear();
    if (tableRetained_) {
        retainedLayers_.assign(layers_.begin(), layers_.end());
    }
    layers_.clear();
}

void SceneSnapshot::noteChange(const Layer &changed, LayerChange change) {
    if (change == LayerChange::Hierarchy || change == LayerChange::Attachment) {
        rebuildPending_ = true;
    }
    pendingChanges_[&changed] |= changeBit(change);
}

std::span<const NodeID> SceneSnapshot::instances(const Layer &layer) const {
    const auto found = instances_.find(&layer);
    if (found == instances_.end()) {
        return {};
    }
    return found->second;
}

NodeID SceneSnapshot::subtreeEnd(NodeID node) const {
    while (node < children_.size()) {
        const auto &children = children_[node];
        if (children.mask != noNode) {
            node = children.mask;
        } else if (!children.sublayers.empty()) {
            node = children.sublayers.back();
        } else if (children.source != noNode) {
            node = children.source;
        } else if (children.background != noNode) {
            node = children.background;
        } else {
            break;
        }
    }
    return node + 1;
}

void SceneSnapshot::prepareLayers(
    const std::shared_ptr<Layer> &root,
    const PrepareContent &prepareContent,
    const FinishLayer &finishLayer,
    double renderScale
) {
    walkLayers(root, [&](const std::shared_ptr<Layer> &layer, NodeID) {
        return prepareContent(layer);
    }, finishLayer, renderScale);
    if (root) {
        damageWholeFrame(*root, renderScale);
    }
}

void SceneSnapshot::walkLayers(
    const std::shared_ptr<Layer> &root,
    const PrepareNodeContent &prepareContent,
    const FinishLayer &finishLayer,
    double renderScale
) {
    rebuildPending_ = false;
    pendingChanges_.clear();
    enteredLayers_.assign(1, {});
    if (root) {
        prepareLayer(root, noNode, prepareContent, finishLayer, renderScale);
    }
    enteredLayers_.clear();
    walkNodes_ = nodes_;
    walkFailed_ = failed_;
    walkHasReferences_ = hasReferences_;
    retainedRoot_ = root.get();
    retainedScale_ = renderScale;
    tableRetained_ = root != nullptr;
    recomputedNodes_ = nodes_.size();
}

bool SceneSnapshot::sourceEntered(const Layer &source) const {
    if (enteredLayers_.empty() || layers_.empty()) {
        return true;
    }
    // Sources outside the walked scene tree remain replayable.
    const Layer *root = layers_.front().get();
    if (&source != root && !source.isDescendantOfLayer(root)) {
        return true;
    }
    return std::any_of(enteredLayers_.rbegin(), enteredLayers_.rend(), [&](const auto &entered) {
        return entered.contains(&source);
    });
}

ProjectionBounds SceneSnapshot::prepareLayer(
    const std::shared_ptr<Layer> &layer,
    NodeID parent,
    const PrepareNodeContent &prepareContent,
    const FinishLayer &finishLayer,
    double renderScale,
    const std::optional<ReplayPlacement> &replay
) {
    const auto node = appendLayer(layer, parent);
    if (!enteredLayers_.empty()) {
        enteredLayers_.back().insert(layer.get());
    }
    const bool replayRoot = replay.has_value();
    replayRoots_[node] = replayRoot;
    scopes_[node] = replayRoot ? node : (parent == noNode ? noNode : scopes_[parent]);
    if (replayRoot) {
        replayPlacements_[node] = replay;
        nodes_[node] = nodeFlags(*layer, parent, &*replay);
    }
    if (std::find(activeLayers_.begin(), activeLayers_.end(), layer.get()) != activeLayers_.end()) {
        failed_[node] = true;
        recursivePortal_ = true;
        portalGate_.report(DiagnosticLevel::Error, "SceneSnapshot", diagnostics::message("recursive Portal reference at ", layer->name().value_or("unnamed layer")));
        geometry_[node] = {{ProjectionBoundsKind::Finite, layer->bounds()}, {}, node, false};
        finishLayer(layer, geometry_[node]);
        return {ProjectionBoundsKind::Finite, layer->bounds()};
    }
    activeLayers_.push_back(layer.get());
    const auto contentRect = prepareContent(layer, node);
    if (std::dynamic_pointer_cast<LayerOutputContent>(layer->content())) {
        outputContentNodes_.push_back(node);
    }
    LayerGeometry geometry(*layer, contentRect);
    // The background layer is the first child: renderers draw it under the layer's own content,
    // a replayed portal source and the sublayers.
    if (const auto &background = layer->backgroundLayer()) {
        children_[node].background = nodes_.size();
        geometry.includeSublayer(*background, prepareLayer(background, node, prepareContent, finishLayer, renderScale));
    }
    if (const auto *portal = dynamic_cast<const PortalLayer *>(layer.get())) {
        hasReferences_ = true;
        const auto source = portal->sourceLayer();
        if (source && !sourceEntered(*source)) {
            // A portal replays only a source already entered during traversal (innermost replay
            // scope outward); a portal drawn before its source displays nothing and hides nothing.
            unresolvedPortalSources_[node] = true;
            IPR_TRACE("SceneSnapshot", "Portal ", layer->name().value_or("unnamed layer"), " cannot find source ",
                source->name().value_or("unnamed layer"));
        } else if (source) {
            const NodeID sourceNode = nodes_.size();
            children_[node].source = sourceNode;
            // The replay prepares its source in a dependence group of its own, released after it.
            enteredLayers_.emplace_back();
            const auto bounds = prepareLayer(
                source,
                node,
                prepareContent,
                finishLayer,
                renderScale,
                replayPlacementForPortal(node, *source)
            );
            enteredLayers_.pop_back();
            geometry.includeSublayer(
                geometryTransform(sourceNode),
                anchor(sourceNode),
                position(sourceNode),
                layoutOrigin(sourceNode),
                bounds
            );
        }
    }
    for (const auto child : layer->sublayers()) {
        const NodeID childNode = nodes_.size();
        children_[node].sublayers.push_back(childNode);
        const auto childBounds = prepareLayer(child, node, prepareContent, finishLayer, renderScale);
        if (isFilterField(*layer, *child)) {
            continue;
        }
        if (const auto frame = meshedFrame(childNode)) {
            geometry.includeSublayerFrame(*frame);
        } else {
            geometry.includeSublayer(*child, childBounds);
        }
    }
    // Prepare the mask in this layer's space without expanding the layer's own bounds; masking is
    // applied at composite time (`FrameBuilder::drawLayerMask`).
    if (const auto &mask = layer->mask()) {
        children_[node].mask = nodes_.size();
        prepareLayer(mask, node, prepareContent, finishLayer, renderScale);
    }
    activeLayers_.pop_back();
    const auto *scopeRoot = layers_[scopes_[node] == noNode ? 0 : scopes_[node]].get();
    const bool cropsBackdropOutput = geometry.applyFiltersAndClip(*layer, renderScale, scopeRoot);
    setHasContent(node, contentRect.kind != ProjectionBoundsKind::Empty);
    const auto bounds = geometry.boundingBox();
    geometry_[node] = {bounds, contentRect, node, cropsBackdropOutput, geometry.rasterBox(), geometry.filterInputBox()};
    finishLayer(layer, geometry_[node]);
    return bounds;
}

bool SceneSnapshot::prepareLayersIncrementally(
    const std::shared_ptr<Layer> &root,
    const PrepareNodeContent &prepareContent,
    const FinishLayer &finishLayer,
    double renderScale
) {
    bool reuse = tableRetained_ && !rebuildPending_ && !recursivePortal_ && !sceneFullRebuildRequested() && root &&
        root.get() == retainedRoot_ && renderScale == retainedScale_ && retainedLayers_.size() == walkNodes_.size();
    const size_t count = walkNodes_.size();
    std::vector<uint8_t> changes;
    if (reuse) {
        layers_.resize(count);
        for (NodeID node = 0; node < count && reuse; ++node) {
            layers_[node] = retainedLayers_[node].lock();
            reuse = layers_[node] != nullptr;
        }
    }
    if (reuse) {
        changes.assign(count, 0);
        for (const auto &[layer, bits] : pendingChanges_) {
            const auto found = instances_.find(layer);
            if (found == instances_.end()) {
                reuse = false;
                break;
            }
            for (const NodeID node : found->second) {
                changes[node] |= bits;
            }
        }
        outputOnlyChanges_.assign(count, false);
        for (const NodeID node : outputContentNodes_) {
            outputOnlyChanges_[node] = changes[node] == 0;
            changes[node] |= changeBit(LayerChange::Content);
        }
        // A replay root's placement follows its portal's ancestors and its source's placement, which
        // change without a change to the portal or the source (`PortalLayer` match flags): each moved
        // replay root is prepared again, and its portal's extent with it.
        for (const NodeID node : updateReplayPlacements()) {
            changes[node] |= changeBit(LayerChange::Layout);
        }
        // An SDF layer draws the element layers of its subtree into its field: a change to one, or
        // to a layer between it and the SDF layer, prepares the SDF layer. Children follow their
        // parents, so one descending pass reaches it.
        std::vector<bool> insideField(count, false);
        for (NodeID node = 0; node < count; ++node) {
            const NodeID parent = walkNodes_[node].parent;
            insideField[node] = parent != noNode &&
                (insideField[parent] || walkNodes_[parent].drawsField);
        }
        for (NodeID node = count; node-- > 0;) {
            const NodeID parent = walkNodes_[node].parent;
            if (changes[node] && parent != noNode && insideField[node]) {
                changes[parent] |= changeBit(LayerChange::Content);
            }
        }
        for (NodeID node = 0; node < count && reuse; ++node) {
            reuse = !changes[node] || childrenMatch(node);
        }
    }
    if (!reuse) {
        const bool canPreserveDamage =
            root && tableRetained_ && root.get() == retainedRoot_ && renderScale == retainedScale_ &&
            !recursivePortal_ && !sceneFullRebuildRequested() && !wholeFrameInvalidated_ &&
            !frameBounds_.empty() && frameBounds_.size() == walkNodes_.size() &&
            frameTransforms_.size() == walkNodes_.size() && retainedLayers_.size() == walkNodes_.size();
        struct PreviousNode {
            const Layer *layer = nullptr;
            const Layer *parent = nullptr;
            NodeID oldNode = noNode;
            PixelBounds bounds{};
            ProjectionMatrix transform{};
            SceneNode flags{};
            std::optional<ReplayPlacement> replay;
            uint8_t pendingBits = 0;
            bool clipsToBounds = false;
        };
        std::vector<std::shared_ptr<Layer>> keepAlive;
        std::vector<NodeID> previousParents;
        std::vector<bool> wasReferencedSource;
        std::vector<PreviousNode> previousNodes;
        std::vector<PixelBounds> expiredBounds;
        std::vector<NodeID> expiredParents;
        std::vector<bool> expiredCrossOrder;
        const PixelBounds previousExtent = frameExtent_;
        if (canPreserveDamage) {
            keepAlive.resize(count);
            previousParents.resize(count, noNode);
            wasReferencedSource.assign(count, false);
            for (const auto &binding : previousBindings_) {
                if (binding.source < count) {
                    wasReferencedSource[binding.source] = true;
                }
            }
            previousNodes.reserve(count);
            for (NodeID node = 0; node < count; ++node) {
                keepAlive[node] = retainedLayers_[node].lock();
                previousParents[node] = walkNodes_[node].parent;
            }
            for (NodeID node = 0; node < count; ++node) {
                const Layer *layerPtr = keepAlive[node].get();
                if (!layerPtr) {
                    expiredBounds.push_back(frameBounds_[node]);
                    expiredParents.push_back(walkNodes_[node].parent);
                    const auto &flags = walkNodes_[node];
                    expiredCrossOrder.push_back(
                        flags.drawsField || flags.replaysSource || flags.isMask || wasReferencedSource[node]
                    );
                    continue;
                }
                const NodeID parentNode = walkNodes_[node].parent;
                const Layer *parentPtr = parentNode != noNode && parentNode < count ? keepAlive[parentNode].get() : nullptr;
                uint8_t bits = 0;
                if (const auto found = pendingChanges_.find(layerPtr); found != pendingChanges_.end()) {
                    bits = found->second;
                }
                previousNodes.push_back({
                    layerPtr,
                    parentPtr,
                    node,
                    frameBounds_[node],
                    frameTransforms_[node],
                    walkNodes_[node],
                    node < replayPlacements_.size() ? replayPlacements_[node] : std::nullopt,
                    bits,
                    layerPtr->clipToBounds(),
                });
            }
        }
        clearNodeTable();
        sourceHidden_.clear();
        walkLayers(root, prepareContent, finishLayer, renderScale);
        if (!root) {
            damage_.clear();
            fullDamage_ = true;
            return false;
        }
        if (!canPreserveDamage) {
            damageWholeFrame(*root, renderScale);
            return false;
        }
        updateFrameBounds(*root, renderScale);
        if (frameExtent_ != previousExtent) {
            damagePreparedFrame();
            return false;
        }
        const auto isPassThrough = [](const SceneNode &node, bool clipsToBounds) {
            return !clipsToBounds && !node.hasContent && !node.hasGradient && !node.hasShadow && !node.hasFilters &&
                   !node.hasImageShadow && !node.hasMask && !node.meshed && !node.blendsSubtree &&
                   !node.isolatesCompositing && !node.groupsBlending && !node.capturesBackdrop && !node.drawsField &&
                   !node.translucent && !node.clipsRoundedBounds && !node.drawsOutput && !node.replaysSource &&
                   !node.isMask;
        };
        const auto flagsMatch = [](const SceneNode &a, const SceneNode &b) {
            return a.hasContent == b.hasContent && a.hasGradient == b.hasGradient && a.hasShadow == b.hasShadow &&
                   a.hasFilters == b.hasFilters && a.hasImageShadow == b.hasImageShadow &&
                   a.capturesBackdrop == b.capturesBackdrop && a.drawsField == b.drawsField &&
                   a.hasRasterizer == b.hasRasterizer && a.drawsOutput == b.drawsOutput &&
                   a.drawsVibrantCoverage == b.drawsVibrantCoverage && a.transformClass == b.transformClass &&
                   a.replaysSource == b.replaysSource && a.translucent == b.translucent &&
                   a.blendsSubtree == b.blendsSubtree && a.isolatesCompositing == b.isolatesCompositing &&
                   a.groupsBlending == b.groupsBlending && a.clipsRoundedBounds == b.clipsRoundedBounds &&
                   a.bracketsRoundedClip == b.bracketsRoundedClip && a.masksCornersInPlace == b.masksCornersInPlace &&
                   a.drawsOwnRoundedShapes == b.drawsOwnRoundedShapes && a.hasMask == b.hasMask &&
                   a.invertsMask == b.invertsMask && a.isMask == b.isMask && a.meshed == b.meshed;
        };
        struct KeyHash {
            size_t operator()(const std::pair<const Layer *, const Layer *> &key) const noexcept {
                const size_t h1 = std::hash<const Layer *>{}(key.first);
                const size_t h2 = std::hash<const Layer *>{}(key.second);
                return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
            }
        };
        using NodeKey = std::pair<const Layer *, const Layer *>;
        std::unordered_map<NodeKey, std::vector<size_t>, KeyHash> oldByKey;
        oldByKey.reserve(previousNodes.size());
        for (size_t index = 0; index < previousNodes.size(); ++index) {
            oldByKey[{previousNodes[index].layer, previousNodes[index].parent}].push_back(index);
        }
        const size_t newCount = layers_.size();
        std::unordered_map<NodeKey, std::vector<NodeID>, KeyHash> newByKey;
        newByKey.reserve(newCount);
        for (NodeID node = 0; node < newCount; ++node) {
            const NodeID parent = nodes_[node].parent;
            const Layer *parentPtr = parent != noNode ? layers_[parent].get() : nullptr;
            newByKey[{layers_[node].get(), parentPtr}].push_back(node);
        }
        damage_.clear();
        fullDamage_ = false;
        const bool hasBackdrops = std::any_of(nodes_.begin(), nodes_.end(), [](const SceneNode &node) {
            return node.capturesBackdrop;
        });
        const auto addBackdropDamage = [&](NodeID node, PixelBounds bounds) {
            if (!hasBackdrops) {
                return;
            }
            bounds = intersectedPixelBounds(bounds, frameExtent_);
            if (!isEmptyPixelBounds(bounds)) {
                backdropDamage_.push_back({node, bounds});
            }
        };
        std::unordered_set<const Layer *> changedLayers;
        std::unordered_set<const Layer *> changedSubtrees;
        std::vector<bool> damagedNew(newCount, false);
        const auto markSubtreeAncestors = [&](const Layer *layerPtr) {
            for (const Layer *current = layerPtr; current; current = current->superlayer()) {
                if (!changedSubtrees.insert(current).second) {
                    break;
                }
            }
        };
        const auto damageNewNode = [&](NodeID node, NodeID backdropNode) {
            if (!damagedNew[node]) {
                damagedNew[node] = true;
                damage_.add(frameBounds_[node]);
                addBackdropDamage(backdropNode, frameBounds_[node]);
            }
            changedLayers.insert(layers_[node].get());
            markSubtreeAncestors(layers_[node].get());
        };
        // Any change inside a mask or SDF field subtree affects the mask's owner or the SDF layer.
        const auto propagateToEnclosingFieldOrMask = [&](NodeID node) {
            for (NodeID current = node; current != noNode; current = nodes_[current].parent) {
                if (nodes_[current].drawsField) {
                    damageNewNode(current, current);
                }
                if (nodes_[current].isMask && nodes_[current].parent != noNode) {
                    damageNewNode(nodes_[current].parent, nodes_[current].parent);
                }
            }
        };
        const auto propagateRemovedToLiveParent = [&](const Layer *parentPtr) {
            if (!parentPtr) {
                return;
            }
            markSubtreeAncestors(parentPtr);
            if (const auto found = instances_.find(parentPtr); found != instances_.end()) {
                for (const NodeID parentNode : found->second) {
                    propagateToEnclosingFieldOrMask(parentNode);
                }
            }
        };
        const auto liveAncestorBackdropNode = [&](NodeID oldParent) -> NodeID {
            for (NodeID cur = oldParent; cur != noNode && cur < keepAlive.size(); cur = previousParents[cur]) {
                const Layer *ancestorPtr = keepAlive[cur].get();
                if (!ancestorPtr) {
                    continue;
                }
                if (const auto found = instances_.find(ancestorPtr); found != instances_.end() && !found->second.empty()) {
                    return *std::min_element(found->second.begin(), found->second.end());
                }
            }
            return 0;
        };
        for (size_t index = 0; index < expiredBounds.size(); ++index) {
            damage_.add(expiredBounds[index]);
            const NodeID parent = expiredParents[index];
            const NodeID backdropNode = expiredCrossOrder[index] ? 0 : liveAncestorBackdropNode(parent);
            addBackdropDamage(backdropNode, expiredBounds[index]);
            if (parent != noNode && parent < keepAlive.size() && keepAlive[parent]) {
                propagateRemovedToLiveParent(keepAlive[parent].get());
            }
        }
        // Check sibling order among kept children of each parent.
        std::vector<NodeID> matchedOldNode(newCount, noNode);
        std::vector<size_t> matchedPrevIndex(newCount, SIZE_MAX);
        for (const auto &[key, oldIndices] : oldByKey) {
            const auto found = newByKey.find(key);
            if (found == newByKey.end()) {
                for (const size_t prevIndex : oldIndices) {
                    const auto &prev = previousNodes[prevIndex];
                    damage_.add(prev.bounds);
                    const bool crossOrderCapable =
                        prev.flags.drawsField || prev.flags.replaysSource || prev.flags.isMask ||
                        (prev.oldNode < wasReferencedSource.size() && wasReferencedSource[prev.oldNode]);
                    const NodeID oldParent = prev.oldNode < previousParents.size() ? previousParents[prev.oldNode] : noNode;
                    const NodeID backdropNode = crossOrderCapable ? 0 : liveAncestorBackdropNode(oldParent);
                    addBackdropDamage(backdropNode, prev.bounds);
                    changedLayers.insert(prev.layer);
                    propagateRemovedToLiveParent(prev.parent);
                }
                continue;
            }
            const auto &newNodes = found->second;
            if (oldIndices.size() != newNodes.size()) {
                for (const size_t prevIndex : oldIndices) {
                    damage_.add(previousNodes[prevIndex].bounds);
                    addBackdropDamage(0, previousNodes[prevIndex].bounds);
                }
                for (const NodeID newNode : newNodes) {
                    damageNewNode(newNode, 0);
                    propagateToEnclosingFieldOrMask(newNode);
                }
                continue;
            }
            for (size_t slot = 0; slot < oldIndices.size(); ++slot) {
                matchedPrevIndex[newNodes[slot]] = oldIndices[slot];
                matchedOldNode[newNodes[slot]] = previousNodes[oldIndices[slot]].oldNode;
            }
        }
        std::vector<bool> reordered(newCount, false);
        for (NodeID parent = 0; parent < newCount; ++parent) {
            NodeID lastOld = 0;
            bool sawKept = false;
            bool parentReordered = false;
            for (const NodeID child : children_[parent].sublayers) {
                if (matchedOldNode[child] == noNode) {
                    continue;
                }
                if (sawKept && matchedOldNode[child] < lastOld) {
                    parentReordered = true;
                    break;
                }
                lastOld = matchedOldNode[child];
                sawKept = true;
            }
            if (parentReordered) {
                for (const NodeID child : children_[parent].sublayers) {
                    if (matchedOldNode[child] != noNode) {
                        reordered[child] = true;
                    }
                }
            }
        }
        for (NodeID newNode = 0; newNode < newCount; ++newNode) {
            const size_t prevIndex = matchedPrevIndex[newNode];
            if (prevIndex == SIZE_MAX) {
                // Added or reparented node.
                damageNewNode(newNode, newNode);
                propagateToEnclosingFieldOrMask(newNode);
                continue;
            }
            const auto &prev = previousNodes[prevIndex];
            const auto &curr = nodes_[newNode];
            const bool currClips = layers_[newNode]->clipToBounds();
            const uint8_t nonHierarchyBits = static_cast<uint8_t>(prev.pendingBits & ~changeBit(LayerChange::Hierarchy));
            const bool hierarchyPending = (prev.pendingBits & changeBit(LayerChange::Hierarchy)) != 0;
            const bool passThrough = isPassThrough(prev.flags, prev.clipsToBounds) && isPassThrough(curr, currClips);
            bool changed = reordered[newNode] || !flagsMatch(prev.flags, curr) ||
                           prev.clipsToBounds != currClips || prev.replay != replayPlacements_[newNode];
            if (!changed) {
                if (passThrough) {
                    changed = nonHierarchyBits != 0 &&
                              (nonHierarchyBits != changeBit(LayerChange::Layout) || prev.transform != frameTransforms_[newNode]);
                } else {
                    const bool containerNeedsFullRedraw =
                        hierarchyPending &&
                        (curr.hasFilters || curr.hasImageShadow || curr.hasMask || curr.meshed ||
                            curr.blendsSubtree || curr.isolatesCompositing || curr.groupsBlending ||
                            curr.drawsField || curr.translucent || prev.flags.hasFilters ||
                            prev.flags.hasImageShadow || prev.flags.hasMask || prev.flags.meshed ||
                            prev.flags.blendsSubtree || prev.flags.isolatesCompositing ||
                            prev.flags.groupsBlending || prev.flags.drawsField || prev.flags.translucent);
                    changed = nonHierarchyBits != 0 || containerNeedsFullRedraw ||
                              prev.bounds != frameBounds_[newNode] || prev.transform != frameTransforms_[newNode];
                }
            }
            if (!changed && prev.bounds != frameBounds_[newNode] && outputRegionReadsOtherLayers(*layers_[newNode])) {
                changed = true;
            }
            if (changed) {
                const NodeID backdropNode =
                    reordered[newNode] ? (nodes_[newNode].parent != noNode ? nodes_[newNode].parent : 0) : newNode;
                if (prev.bounds != frameBounds_[newNode]) {
                    damage_.add(prev.bounds);
                    addBackdropDamage(backdropNode, prev.bounds);
                }
                damageNewNode(newNode, backdropNode);
                propagateToEnclosingFieldOrMask(newNode);
                for (const NodeID sublayer : children_[newNode].sublayers) {
                    if (needsTransparentSource(layers_[sublayer]->compositingMode())) {
                        damageNewNode(sublayer, sublayer);
                    }
                }
            }
        }
        // LayerOutputContent nodes whose source subtree changed.
        for (const NodeID node : outputContentNodes_) {
            const auto content = std::dynamic_pointer_cast<LayerOutputContent>(layers_[node]->content());
            const auto output = content ? content->output() : nullptr;
            const auto source = output ? output->sourceLayer() : nullptr;
            if (!source || changedSubtrees.contains(source.get())) {
                damageNewNode(node, node);
            }
        }
        // Filter sources whose source layer changed damage their consumers.
        for (const auto &source : filterSources_) {
            if (source.source && changedLayers.contains(source.source.get())) {
                damageNewNode(source.consumerNode, source.consumerNode);
            }
        }
        damage_.intersect(frameExtent_);
        return false;
    }
    pendingChanges_.clear();
    recomputedNodes_ = 0;
    // Pre-order numbering puts every node after its ancestors: the highest pending node is never
    // an ancestor of another pending node, so each node is recomputed after its children.
    std::set<NodeID, std::greater<>> pending;
    for (NodeID node = 0; node < count; ++node) {
        if (changes[node]) {
            pending.insert(node);
        }
    }
    // A layer bounded by another layer's field or placement is not reached through its sublayers'
    // extents: any change may move it, so it is recomputed, and its ancestors only if it moves.
    if (!pending.empty()) {
        for (NodeID node = 0; node < count; ++node) {
            if (outputRegionReadsOtherLayers(*layers_[node])) {
                pending.insert(node);
            }
        }
    }
    while (!pending.empty()) {
        const NodeID node = *pending.begin();
        pending.erase(pending.begin());
        const auto &layer = layers_[node];
        const auto previous = geometry_[node];
        ProjectionBounds contentRect = previous.contentRect;
        if (changes[node]) {
            const auto &replay = replayPlacements_[node];
            walkNodes_[node] = nodeFlags(*layer, walkNodes_[node].parent, replay ? &*replay : nullptr);
            contentRect = prepareContent(layer, node);
        }
        geometry_[node] = localGeometry(node, contentRect, renderScale);
        walkNodes_[node].hasContent = contentRect.kind != ProjectionBoundsKind::Empty;
        finishLayer(layer, geometry_[node]);
        ++recomputedNodes_;
        const NodeID parent = walkNodes_[node].parent;
        if (parent != noNode && (changes[node] || !sameBounds(previous.boundingBox, geometry_[node].boundingBox))) {
            pending.insert(parent);
        }
    }
    nodes_ = walkNodes_;
    failed_ = walkFailed_;
    hasReferences_ = walkHasReferences_;
    sourceHidden_.assign(count, false);
    collectFilterSources();
    if (frameBounds_.size() != count || std::exchange(wholeFrameInvalidated_, false)) {
        damageWholeFrame(*root, renderScale);
    } else if (std::any_of(changes.begin(), changes.end(), [](uint8_t bits) { return bits != 0; })) {
        std::vector<PixelBounds> previousBounds = std::move(frameBounds_);
        updateFrameBounds(*root, renderScale);
        damageChangedNodes(changes, previousBounds);
    } else {
        // Nothing changed: every node keeps its bounds and nothing is damaged.
        damage_.clear();
        fullDamage_ = false;
    }
    return true;
}

namespace {

/// The largest length a unit length in `transform`'s source becomes in its destination, bounded
/// from above by the column sums of the linear part.
double maximumScale(const ProjectionMatrix &transform) {
    return std::max(std::abs(transform[0]) + std::abs(transform[3]), std::abs(transform[1]) + std::abs(transform[4]));
}

/// How far, in the layer's points, a change in what the layer draws can move the pixels its filters
/// and shadow produce: the filter chain's reach and the shadow's offset and blur margin
/// (`layerShadowBounds`).
double drawnSpread(const Layer &layer) {
    double spread = layer.filters().empty() ? 0 : chainReach(layer);
    if (layer.shadowOpacity() > 0) {
        const auto offset = layer.shadowOffset();
        spread += std::max(std::abs(offset.x), std::abs(offset.y)) + 3.0 * layer.shadowRadius();
    }
    return std::isfinite(spread) ? spread : INFINITY;
}

PixelBounds framePixelBounds(const ProjectionBounds &bounds, const ProjectionMatrix &transform, double spread, PixelBounds extent) {
    if (bounds.kind == ProjectionBoundsKind::Empty) {
        return {};
    }
    if (bounds.kind == ProjectionBoundsKind::Unbounded || !std::isfinite(spread)) {
        return extent;
    }
    const auto mapped = projectedBounds(bounds, transform);
    if (mapped.kind == ProjectionBoundsKind::Unbounded) {
        return extent;
    }
    if (mapped.kind == ProjectionBoundsKind::Empty) {
        return {};
    }
    const double grow = std::ceil(spread) + 1;
    const double minX = std::floor(mapped.rect.origin.x) - grow;
    const double minY = std::floor(mapped.rect.origin.y) - grow;
    const double maxX = std::ceil(mapped.rect.origin.x + mapped.rect.size.width) + grow;
    const double maxY = std::ceil(mapped.rect.origin.y + mapped.rect.size.height) + grow;
    if (!(minX > -1e9 && minY > -1e9 && maxX < 1e9 && maxY < 1e9)) {
        return extent;
    }
    return intersectedPixelBounds({(int32_t)minX, (int32_t)minY, (int32_t)(maxX - minX), (int32_t)(maxY - minY)}, extent);
}

} // namespace

std::optional<ProjectionBounds> SceneSnapshot::meshedFrame(NodeID node) const {
    const auto &layer = *layers_[node];
    const auto mesh = drawnMeshTransform(layer);
    if (!mesh) {
        return std::nullopt;
    }
    return meshedLayerFrame(
        *mesh,
        layer.bounds(),
        layer.clipToBounds(),
        geometry_[node].boundingBox,
        layerToSuperlayer(geometryTransform(node), anchor(node), position(node))
    );
}

ProjectionMatrix SceneSnapshot::sublayerProjection(NodeID node) const {
    const auto transform = geometryTransform(node);
    if (transform == Transform3D{}) {
        const auto origin = layoutOrigin(node);
        return translation(origin.x, origin.y);
    }
    return projection(transform, anchor(node), position(node));
}

namespace {

/// The mapping of a sublayer's space into its superlayer's, as the walk places an ordinary node.
ProjectionMatrix layerProjection(const Layer &layer) {
    if (layer.geometryTransform() == Transform3D{}) {
        const auto origin = layer.layoutOrigin();
        return translation(origin.x, origin.y);
    }
    return projection(layer.geometryTransform(), layer.anchor(), layer.position());
}

Point applyToPoint(const ProjectionMatrix &m, Point point) {
    const double w = m[2] * point.x + m[5] * point.y + m[8];
    const double projected = (w > 0.0) ? (1.0 / w) : INFINITY;
    const double factor = (std::fabs(w - 1.0) < 1e-6) ? 1.0 : projected;
    return {
        (m[0] * point.x + m[3] * point.y + m[6]) * factor,
        (m[1] * point.x + m[4] * point.y + m[7]) * factor,
    };
}

/// Accumulates one quantized ancestor opacity step into the portal replay opacity product.
float sourceOpacityStep(float product, double opacity) {
    return static_cast<float>(renderOpacityByte(opacity)) * ((1.0f / 255.0f) * product);
}

} // namespace

ReplayPlacement SceneSnapshot::replayPlacementForPortal(NodeID portal, const Layer &source) const {
    const auto &portalLayer = static_cast<const PortalLayer &>(*layers_[portal]);
    PortalReplayScene scene;
    const NodeID portalParent = nodes_[portal].parent;
    // Resolve source placement from the innermost replay scope outward, matching `resolveSource`.
    NodeID scopeRoot = noNode;
    for (NodeID scope = scopes_[portal];;) {
        const NodeID root = scope == noNode ? 0 : scope;
        if (source.isDescendantOfLayer(layers_[root].get())) {
            scopeRoot = root;
            break;
        }
        if (scope == noNode) {
            break;
        }
        const NodeID parent = nodes_[scope].parent;
        scope = parent == noNode ? noNode : scopes_[parent];
    }
    // The source and its ancestors up to the scope's root, through the model.
    ProjectionMatrix toSource = translation(0, 0);
    float sourceOpacity = 1.0f;
    const Layer *current = &source;
    const Layer *top = scopeRoot == noNode ? nullptr : layers_[scopeRoot].get();
    for (; current && current != top; current = current->superlayer()) {
        toSource = multiply(layerProjection(*current), toSource);
        sourceOpacity = sourceOpacityStep(sourceOpacity, current->opacity());
    }
    if (scopeRoot != noNode) {
        for (NodeID node = scopeRoot; node != noNode; node = nodes_[node].parent) {
            sourceOpacity = sourceOpacityStep(sourceOpacity, opacity(node));
        }
    }
    if (portalParent != noNode) {
        scene.portalFrame = sublayerProjection(portal);
        ProjectionMatrix toParent = translation(0, 0);
        if (scopeRoot != noNode) {
            std::unordered_set<NodeID> above;
            for (NodeID node = scopeRoot; node != noNode; node = nodes_[node].parent) {
                above.insert(node);
            }
            NodeID shared = portalParent;
            ProjectionMatrix parentUp = translation(0, 0);
            for (; shared != noNode && !above.contains(shared); shared = nodes_[shared].parent) {
                parentUp = multiply(sublayerProjection(shared), parentUp);
            }
            ProjectionMatrix sourceUp = toSource;
            for (NodeID node = scopeRoot; node != shared; node = nodes_[node].parent) {
                sourceUp = multiply(sublayerProjection(node), sourceUp);
            }
            toParent = multiply(fusedInverse(parentUp), sourceUp);
        }
        const auto &bounds = source.bounds();
        const double x = bounds.origin.x;
        const double y = bounds.origin.y;
        const double width = bounds.size.width;
        const double height = bounds.size.height;
        const std::array<Point, 4> corners{
            Point{x, y}, Point{width + x, y}, Point{width + x, height + y}, Point{x, height + y}
        };
        for (size_t index = 0; index < 4; ++index) {
            scene.corners[index] = applyToPoint(toParent, corners[index]);
        }
    }
    scene.sourceOpacity = sourceOpacity;
    float parents = 1.0f;
    for (NodeID node = portalParent; node != noNode; node = nodes_[node].parent) {
        parents = (parents * (1.0f / 255.0f)) * static_cast<float>(renderOpacityByte(opacity(node)));
    }
    scene.parentsOpacity = parents;
    return portalReplayPlacement(portalLayer, source, scene);
}

std::vector<NodeID> SceneSnapshot::updateReplayPlacements() {
    std::vector<NodeID> changed;
    for (NodeID node = 0; node < layers_.size(); ++node) {
        if (!replayRoots_[node] || nodes_[node].parent == noNode) {
            continue;
        }
        auto placement = replayPlacementForPortal(nodes_[node].parent, *layers_[node]);
        if (replayPlacements_[node] != placement) {
            replayPlacements_[node] = placement;
            changed.push_back(node);
        }
    }
    return changed;
}

void SceneSnapshot::updateFrameBounds(const Layer &root, double renderScale) {
    const Rect rootBounds = root.bounds();
    frameExtent_ = {
        0,
        0,
        (int32_t)std::ceil(rootBounds.size.width * renderScale),
        (int32_t)std::ceil(rootBounds.size.height * renderScale)
    };
    const size_t count = layers_.size();
    frameBounds_.assign(count, {});
    frameTransforms_.resize(count);
    // The frame pixels a change below a node spreads by: its ancestors' and its own filter and
    // shadow reach. A node's own reach is already in its drawn extent; its sublayers add it.
    std::vector<double> sublayerSpreads(count, 0);
    // The meshed node a node is drawn in, itself included; none outside a mesh.
    std::vector<NodeID> meshedAncestors(count, noNode);
    for (NodeID node = 0; node < count; ++node) {
        const NodeID parent = nodes_[node].parent;
        double spread = 0;
        if (parent == noNode) {
            const ProjectionMatrix scale{renderScale, 0, 0, 0, renderScale, 0, 0, 0, 1};
            frameTransforms_[node] = multiply(scale, translation(-rootBounds.origin.x, -rootBounds.origin.y));
        } else {
            frameTransforms_[node] = multiply(frameTransforms_[parent], sublayerProjection(node));
            spread = sublayerSpreads[parent];
        }
        sublayerSpreads[node] = spread + drawnSpread(*layers_[node]) * maximumScale(frameTransforms_[node]);
        if (parent != noNode && meshedAncestors[parent] != noNode) {
            // Inside a meshed group a change reaches the whole frame of the mesh (`MeshTransform::applyRect`
            // returns the whole frame for any part of the bounds).
            meshedAncestors[node] = meshedAncestors[parent];
            frameBounds_[node] = frameBounds_[meshedAncestors[node]];
            continue;
        }
        if (const auto frame = parent == noNode ? std::nullopt : meshedFrame(node)) {
            meshedAncestors[node] = node;
            frameBounds_[node] = framePixelBounds(*frame, frameTransforms_[parent], spread, frameExtent_);
            continue;
        }
        frameBounds_[node] =
            framePixelBounds(geometry_[node].boundingBox, frameTransforms_[node], spread, frameExtent_);
        if (parent != noNode && needsTransparentSource(layers_[node]->compositingMode())) {
            // The layer also clears the rest of the clip it is drawn in (`RenderContent::transparentSourceClip`):
            // a change reaches up to the nearest ancestor that bounds what its subtree draws, a clip or a
            // group, or the whole frame.
            NodeID bound = parent;
            while (bound != noNode && !layers_[bound]->clipToBounds() && !nodes_[bound].hasFilters &&
                   !nodes_[bound].blendsSubtree && !nodes_[bound].isolatesCompositing && !drawsBlendingGroup(bound)) {
                bound = nodes_[bound].parent;
            }
            frameBounds_[node] = bound == noNode ? frameExtent_ : unitedPixelBounds(frameBounds_[node], frameBounds_[bound]);
        }
    }
}

void SceneSnapshot::damageWholeFrame(const Layer &root, double renderScale) {
    wholeFrameInvalidated_ = false;
    updateFrameBounds(root, renderScale);
    damagePreparedFrame();
}

void SceneSnapshot::damagePreparedFrame() {
    damage_.clear();
    damage_.add(frameExtent_);
    fullDamage_ = true;
}

void SceneSnapshot::damagePreparedNode(NodeID node) {
    if (fullDamage_ || node >= nodes_.size() || node >= layers_.size()) {
        return;
    }
    const bool hasBackdrops = composition_.nodes.size() == nodes_.size() && !nodes_.empty() &&
                              composition_.nodes[0].containsBackdrop;
    std::unordered_set<const Layer *> damagedLayers;
    const auto damageInstance = [&](NodeID target) {
        if (target >= frameBounds_.size()) {
            return;
        }
        const PixelBounds bounds = intersectedPixelBounds(frameBounds_[target], frameExtent_);
        if (isEmptyPixelBounds(bounds)) {
            return;
        }
        damage_.add(bounds);
        if (hasBackdrops) {
            backdropDamage_.push_back({target, bounds});
        }
        damagedLayers.insert(layers_[target].get());
    };
    const Layer *sourceLayer = layers_[node].get();
    for (const NodeID instance : instances(*sourceLayer)) {
        damageInstance(instance);
    }
    const NodeID end = subtreeEnd(node);
    for (const NodeID portalNode : fieldAndPortalNodes_) {
        if (!nodes_[portalNode].replaysSource) {
            continue;
        }
        const auto *portal = static_cast<const PortalLayer *>(layers_[portalNode].get());
        const auto portalSource = portal->sourceLayer();
        if (!portalSource) {
            continue;
        }
        const NodeID resolved = resolveSource(portalSource, portalNode);
        if (resolved >= node && resolved < end) {
            damageInstance(portalNode);
            if (const NodeID parent = nodes_[portalNode].parent; parent != noNode) {
                damageInstance(parent);
            }
        }
    }
    for (const auto &binding : filterSources_) {
        if (binding.source && damagedLayers.contains(binding.source.get())) {
            damageInstance(binding.consumerNode);
        }
    }
    for (const auto &use : outputUses_) {
        if (use.source != noNode && use.source < nodes_.size() &&
            node >= use.source && node < subtreeEnd(use.source)) {
            damageInstance(use.consumer);
        }
    }
    damage_.intersect(frameExtent_);
}

// A change stays within an independently drawn subtree. A reference crossing its boundary can
// affect an earlier draw: both ends and their ancestors up to the common parent belong to the
// same scope. An edit inside either referenced subtree also reaches that scope.
void SceneSnapshot::updateBackdropDrawOrder() {
    const size_t count = nodes_.size();
    std::vector<bool> crossesBoundary(count, false);
    std::vector<bool> referenceEndpoint(count, false);
    const auto join = [&](NodeID a, NodeID b) {
        if (a == noNode || b == noNode) {
            return;
        }
        referenceEndpoint[a] = referenceEndpoint[b] = true;
        while (a != b) {
            NodeID &later = a > b ? a : b;
            crossesBoundary[later] = true;
            later = nodes_[later].parent;
        }
    };
    const auto isLive = [&](NodeID node) {
        return node < composition_.nodes.size() ? composition_.nodes[node].live : true;
    };
    for (const auto &binding : previousBindings_) {
        if (isLive(binding.source) && isLive(binding.consumer)) {
            join(binding.source, binding.consumer);
        }
    }
    for (NodeID node = 0; node < count; ++node) {
        if (nodes_[node].replaysSource && isLive(node)) {
            const auto *portal = static_cast<const PortalLayer *>(layers_[node].get());
            if (const auto source = portal->sourceLayer()) {
                for (const NodeID instance : instances(*source)) {
                    if (isLive(instance)) {
                        join(node, instance);
                    }
                }
            }
        }
    }
    firstAffectedDraws_.resize(count);
    std::vector<NodeID> enclosingEffect(count, noNode);
    for (NodeID node = 0; node < count; ++node) {
        const auto &item = nodes_[node];
        const NodeID parent = item.parent;
        NodeID first = node;
        if (parent != noNode) {
            first = enclosingEffect[parent] == noNode ? node : enclosingEffect[parent];
            if (crossesBoundary[node] || item.isMask || children_[parent].background == node) {
                first = std::min(first, firstAffectedDraws_[parent]);
            }
            enclosingEffect[node] = enclosingEffect[parent];
        }
        firstAffectedDraws_[node] = first;
        if (referenceEndpoint[node] || item.hasFilters || item.capturesBackdrop || item.hasMask ||
            item.hasImageShadow || item.drawsField || item.meshed) {
            enclosingEffect[node] = first;
        }
    }
}

void SceneSnapshot::damageChangedNodes(const std::vector<uint8_t> &changes, const std::vector<PixelBounds> &previousBounds) {
    damage_.clear();
    fullDamage_ = false;
    const bool hasBackdrops = composition_.nodes.size() == nodes_.size() && !nodes_.empty() &&
                              composition_.nodes[0].containsBackdrop;
    const auto damageNode = [&](NodeID node) {
        if (hasBackdrops) {
            const auto add = [&](PixelBounds bounds) {
                bounds = intersectedPixelBounds(bounds, frameExtent_);
                if (!isEmptyPixelBounds(bounds)) {
                    backdropDamage_.push_back({node, bounds});
                }
            };
            if (node < previousBounds.size() && previousBounds[node] != frameBounds_[node]) {
                add(previousBounds[node]);
            }
            add(frameBounds_[node]);
        }
        if (node < previousBounds.size()) {
            damage_.add(previousBounds[node]);
        }
        damage_.add(frameBounds_[node]);
    };
    std::unordered_set<const Layer *> changedLayers;
    // A layer that shows another layer's output (`LayerOutputContent`) is prepared again every update, but
    // its pixels change only with its source's subtree: the layers above every changed node.
    const auto outputOnly = [&](NodeID node) {
        return node < outputOnlyChanges_.size() && outputOnlyChanges_[node];
    };
    std::unordered_set<const Layer *> changedSubtrees;
    for (NodeID node = 0; node < changes.size(); ++node) {
        if (!changes[node] || outputOnly(node)) {
            continue;
        }
        for (NodeID ancestor = node; ancestor != noNode && ancestor < nodes_.size(); ancestor = nodes_[ancestor].parent) {
            if (!changedSubtrees.insert(layers_[ancestor].get()).second) {
                break;
            }
        }
    }
    for (NodeID node = 0; node < changes.size(); ++node) {
        if (changes[node] && outputOnly(node)) {
            const auto content = std::dynamic_pointer_cast<LayerOutputContent>(layers_[node]->content());
            const auto output = content ? content->output() : nullptr;
            const auto source = output ? output->sourceLayer() : nullptr;
            const bool moved = node < previousBounds.size() && previousBounds[node] != frameBounds_[node];
            if (moved || !source || changedSubtrees.contains(source.get())) {
                damageNode(node);
                changedLayers.insert(layers_[node].get());
            }
            continue;
        }
        if (changes[node]) {
            damageNode(node);
            changedLayers.insert(layers_[node].get());
            // A sublayer that clears the rest of what bounds it reaches as far as this layer lets it: whether
            // the layer clips or groups its blend (`allowsGroupBlending`) moves that bound.
            for (const NodeID sublayer : children_[node].sublayers) {
                if (needsTransparentSource(layers_[sublayer]->compositingMode())) {
                    damageNode(sublayer);
                }
            }
        } else if (node < previousBounds.size() && previousBounds[node] != frameBounds_[node] &&
                   outputRegionReadsOtherLayers(*layers_[node])) {
            // Bounded by another layer's field or placement, it moved without a change of its own.
            damageNode(node);
        }
    }
    // A filter that reads another layer (a glass shape, a highlight's source)
    // redraws its consumer wherever the source changed.
    for (const auto &source : filterSources_) {
        if (source.source && changedLayers.contains(source.source.get())) {
            damageNode(source.consumerNode);
        }
    }
    damage_.intersect(frameExtent_);
}

bool SceneSnapshot::childrenMatch(NodeID node) const {
    const auto &layer = *layers_[node];
    const auto &children = children_[node];
    const auto &background = layer.backgroundLayer();
    if ((children.background == noNode) != (background == nullptr) ||
        (background && layers_[children.background] != background)) {
        return false;
    }
    const auto *portal = dynamic_cast<const PortalLayer *>(&layer);
    const auto portalSource = portal ? portal->sourceLayer() : nullptr;
    // An unresolved portal recorded no replay; its source still decides whether the walk would differ.
    const auto source = portalSource && !unresolvedPortalSources_[node] ? portalSource : nullptr;
    if (portalSource && unresolvedPortalSources_[node] && children.source != noNode) {
        return false;
    }
    if ((children.source == noNode) != (source == nullptr) || (source && layers_[children.source] != source)) {
        return false;
    }
    const auto &mask = layer.mask();
    if ((children.mask == noNode) != (mask == nullptr) || (mask && layers_[children.mask] != mask)) {
        return false;
    }
    const auto &sublayers = layer.sublayers();
    if (sublayers.size() != children.sublayers.size()) {
        return false;
    }
    for (size_t index = 0; index < sublayers.size(); ++index) {
        if (layers_[children.sublayers[index]] != sublayers[index]) {
            return false;
        }
    }
    return true;
}

SceneSnapshot::LayerGeometryResult SceneSnapshot::localGeometry(NodeID node, ProjectionBounds contentRect, double renderScale) const {
    const auto &layer = *layers_[node];
    const auto &children = children_[node];
    LayerGeometry geometry(layer, contentRect);
    if (children.background != noNode) {
        geometry.includeSublayer(*layers_[children.background], geometry_[children.background].boundingBox);
    }
    if (children.source != noNode) {
        const NodeID source = children.source;
        geometry.includeSublayer(
            geometryTransform(source),
            anchor(source),
            position(source),
            layoutOrigin(source),
            geometry_[source].boundingBox
        );
    }
    for (const NodeID child : children.sublayers) {
        if (isFilterField(layer, *layers_[child])) {
            continue;
        }
        if (const auto frame = meshedFrame(child)) {
            geometry.includeSublayerFrame(*frame);
        } else {
            geometry.includeSublayer(*layers_[child], geometry_[child].boundingBox);
        }
    }
    const auto *scopeRoot = layers_[scopes_[node] == noNode ? 0 : scopes_[node]].get();
    const bool cropsBackdropOutput = geometry.applyFiltersAndClip(layer, renderScale, scopeRoot);
    return {geometry.boundingBox(), contentRect, node, cropsBackdropOutput, geometry.rasterBox(), geometry.filterInputBox()};
}

void SceneSnapshot::collectFilterSources() {
    filterSources_.clear();
    for (NodeID node = 0; node < layers_.size(); ++node) {
        const auto &layer = layers_[node];
        for (const auto &filter : layer->filters()) {
            for (const auto &source : resolvedSourceLayers(*filter, renderTree_)) {
                filterSources_.push_back({source, layer, filter, node});
            }
        }
    }
}

std::vector<std::string> SceneSnapshot::verifyAgainstFullWalk(
    const std::shared_ptr<Layer> &root,
    const PrepareNodeContent &prepareContent,
    double renderScale,
    std::optional<double> opacityCullThreshold
) const {
    SceneSnapshot full;
    full.setRenderTree(renderTree_);
    full.beginFrame();
    full.walkLayers(root, prepareContent, [](const auto &, const auto &) {}, renderScale);
    std::vector<std::string> differences;
    const auto name = [&](NodeID node) {
        return layers_[node]->name().value_or("node " + std::to_string(node));
    };
    if (full.layers_.size() != layers_.size()) {
        differences.push_back("node count " + std::to_string(layers_.size()) + " against " + std::to_string(full.layers_.size()));
        return differences;
    }
    for (NodeID node = 0; node < layers_.size(); ++node) {
        if (full.layers_[node] != layers_[node]) {
            differences.push_back("node " + std::to_string(node) + " holds another layer");
            continue;
        }
        if (!(full.walkNodes_[node] == walkNodes_[node])) {
            differences.push_back(name(node) + ": flags differ");
        }
        if (full.replayPlacements_[node] != replayPlacements_[node]) {
            differences.push_back(name(node) + ": replay placement differs");
        }
        if (full.scopes_[node] != scopes_[node] || full.replayRoots_[node] != replayRoots_[node] ||
            full.walkFailed_[node] != walkFailed_[node]) {
            differences.push_back(name(node) + ": scope or failure differs");
        }
        const auto &expected = full.geometry_[node];
        const auto &actual = geometry_[node];
        if (!sameBounds(expected.boundingBox, actual.boundingBox)) {
            differences.push_back(name(node) + ": bounding box differs");
        }
        if (!sameBounds(expected.contentRect, actual.contentRect)) {
            differences.push_back(name(node) + ": content rect differs");
        }
        if (expected.cropsBackdropOutput != actual.cropsBackdropOutput) {
            differences.push_back(name(node) + ": backdrop output cropping differs");
        }
    }
    if (opacityCullThreshold) {
        full.needsOutputUpdate = needsOutputUpdate;
        full.updateComposition(*opacityCullThreshold);
        if (full.composition_.nodes != composition_.nodes ||
            full.composition_.bindings != composition_.bindings ||
            full.composition_.executionOrder != composition_.executionOrder ||
            full.sourceHidden_ != sourceHidden_ || full.failed_ != failed_) {
            differences.push_back("effective composition, visibility or dependency order differs");
        }
    }
    return differences;
}

SceneNode SceneSnapshot::nodeFlags(const Layer &layer, NodeID parent, const ReplayPlacement *replay) {
    SceneNode node;
    node.parent = parent;
    const FilterChain chain = prepareFilters(layer);
    node.hasFilters = !chain.empty();
    node.filtersNotOpacityCommutative = chain.notOpacityCommutative;
    node.filtersNotPerChannel = chain.notPerChannel;
    node.hasShadow = layerHasExplicitShadow(layer);
    node.hasImageShadow = layerHasImageShadow(layer);
    const auto *gradient = dynamic_cast<const GradientLayer *>(&layer);
    node.hasGradient = gradient && gradient->drawsGradient();
    const auto *field = dynamic_cast<const SDFLayer *>(&layer);
    node.hasRasterizer = field != nullptr;
    node.drawsVibrantCoverage = vibrantCoverageFilter(layer) != nullptr;
    node.capturesBackdrop = layer.capturesBackdrop() || node.drawsVibrantCoverage;
    node.transformClass =
        transformClass(replay ? replayGeometryTransform(layer, *replay) : layer.geometryTransform());
    node.replaysSource = dynamic_cast<const PortalLayer *>(&layer) != nullptr;
    node.drawsField = field != nullptr;
    node.drawsOutput = std::dynamic_pointer_cast<LayerOutputContent>(layer.content()) != nullptr;
    node.minifiesTrilinearly = layer.minificationFilter() == ContentFilter::Trilinear;
    node.antialiasesEdges = layer.allowsEdgeAntialiasing() && layer.edgeAntialiasingMask() != 0;
    node.filtersCarryAxisScale = std::all_of(layer.filters().begin(), layer.filters().end(), [](const auto &filter) {
        return filter->carriesAxisScale();
    });
    node.meshed = drawnMeshTransform(layer) != nullptr;
    // A folded color filter whose alpha is below 1 marks the node translucent for group isolation.
    node.translucent = (replay ? replay->opacity : layer.opacity()) < 1 || chain.foldSetsOpacityFlags;
    node.blendsSubtree = layer.compositingMode() != CompositingMode::SourceOver;
    node.isolatesCompositing = layer.isolatesCompositing();
    node.clipsRoundedBounds = layer.clipToBounds() && layer.hasRoundedCorners();
    node.hasMask = layer.mask() != nullptr;
    node.invertsMask = layer.invertsMask();
    // A mask reached from its layer, not a portal's replay root (which is placed as a sublayer is).
    node.isMask = !replay && parent != noNode && layer.maskedLayer() != nullptr;
    if (node.clipsRoundedBounds && node.transformClass != TransformClass::Projected && !node.antialiasesEdges &&
        !node.replaysSource && !node.hasMask) {
        const auto radii = layer.cornerRadii().values();
        const double maximum = *std::max_element(radii.begin(), radii.end());
        node.bracketsRoundedClip =
            maximum <= std::min(layer.bounds().size.width, layer.bounds().size.height) * 0.5 * 1.00001;
    }
    return node;
}

NodeID SceneSnapshot::appendLayer(const std::shared_ptr<Layer> &layer, NodeID parent) {
    const NodeID index = nodes_.size();
    nodes_.push_back(nodeFlags(*layer, parent));
    if (nodes_.back().drawsField || nodes_.back().replaysSource) {
        fieldAndPortalNodes_.push_back(index);
    }
    layers_.push_back(layer);
    nodeIDs_.try_emplace(layer.get(), index);
    instances_[layer.get()].push_back(index);
    replayRoots_.push_back(false);
    replayPlacements_.emplace_back();
    sourceHidden_.push_back(false);
    failed_.push_back(false);
    unresolvedPortalSources_.push_back(false);
    scopes_.push_back(noNode);
    children_.emplace_back();
    geometry_.push_back({{}, {}, index, false});
    for (const auto &filter : layer->filters()) {
        for (const auto &source : resolvedSourceLayers(*filter, renderTree_)) {
            filterSources_.push_back({source, layer, filter, index});
        }
    }
    return index;
}

NodeID SceneSnapshot::nodeID(const std::shared_ptr<Layer> &layer) const {
    const auto entry = nodeIDs_.find(layer.get());
    return entry == nodeIDs_.end() ? noNode : entry->second;
}

// Descending into a portal's replay marks the replay's layers private unless the portal allows
// backdrop groups, and the mark is inherited by nested replays. A backdrop under
// the mark gets a new group of its own.
bool SceneSnapshot::joinsBackdropGroups(NodeID node) const {
    for (NodeID current = node; current != noNode && current < nodes_.size(); current = parentNode(current)) {
        if (!replayRoots_[current]) {
            continue;
        }
        const NodeID owner = parentNode(current);
        const auto *portal = owner < layers_.size() ? dynamic_cast<const PortalLayer *>(layers_[owner].get()) : nullptr;
        if (!portal || !portal->allowsBackdropGroups()) {
            return false;
        }
    }
    return true;
}

BackdropSourceKey SceneSnapshot::backdropSourceKey(NodeID node) const {
    BackdropSourceKey key;
    for (NodeID scope = node < scopes_.size() ? scopes_[node] : noNode; scope != noNode;) {
        const NodeID owner = parentNode(scope);
        key.push_back(owner < layers_.size() ? layers_[owner]->renderID() : 0);
        scope = owner < scopes_.size() ? scopes_[owner] : noNode;
    }
    std::reverse(key.begin(), key.end());
    return key;
}

ProjectionMatrix SceneSnapshot::backdropTransform(NodeID node, double renderScale) const {
    if (node < frameTransforms_.size() && retainedScale_ == renderScale) {
        return frameTransforms_[node];
    }
    return destinationTransform(*this, node, renderScale);
}

void SceneSnapshot::updateVibrantBackdrop(NodeID node, double renderScale) {
    const auto state = backdropLists_.commitVibrantLayer(layers_[node]);
    backdropStates_[node] =
        backdropLists_.update(state, backdropSourceKey(node), !joinsBackdropGroups(node), backdropSeed_);
    const bool drawn = node < composition_.nodes.size() && composition_.nodes[node].live && !failed_[node] &&
                       drawsVisibly(node);
    // Capture covers the bounding box of the vibrant layer's rendered subtree.
    const ProjectionBounds box = geometry_[node].boundingBox;
    const std::optional<Rect> coverage =
        box.kind == ProjectionBoundsKind::Finite ? std::optional<Rect>(standardized(box.rect)) : std::nullopt;
    backdropUpdate_->prepareLayer(
        backdropStates_[node],
        *layers_[node],
        vibrantMemberProperties(coverage),
        node,
        backdropTransform(node, renderScale),
        box,
        drawn
    );
}

bool SceneSnapshot::sharedBackdropInputUnchanged(const BackdropRecord &record, const void *target) const {
    const auto &group = *record.state->group;
    const auto *buffer = group.buffer.get();
    if (!buffer || buffer->capturingNode != record.node || group.items.size() < 2 || !buffer->persistent ||
        !buffer->output || buffer->target != target || buffer->capturingLayerID != record.state->layerID ||
        group.needsRecapture || !group.recaptureRegion.empty() || group.tracksLuma ||
        group.minimumBlurRadius != FLT_MAX || !group.mergedFilters.empty() || group.mergedFilterCount != 0 ||
        buffer->captureRegion.empty() || buffer->captureRegion != group.visibleRegion ||
        children_[record.node].background != noNode) {
        return false;
    }
    // Membership is collected in reverse tree order. The member that actually sampled the root
    // and its pixel grid must still be the first possible capture in paint order.
    for (const auto &item : group.items) {
        if (item.seed != backdropSeed_ || item.node == noNode || item.state->pending ||
            (item.node < record.node && !isEmptyPixelBounds(item.deviceRegion)) ||
            (item.node == record.node && item.transform != buffer->geometry.bufferTransform)) {
            return false;
        }
    }
    PixelBounds coverage;
    for (const auto &rect : buffer->captureRegion) {
        coverage = unitedPixelBounds(coverage, rect);
    }
    const int32_t pad = backdropSamplingOutset(group.scale());
    const PixelBounds sampled{
        coverage.x - pad, coverage.y - pad, coverage.width + 2 * pad, coverage.height + 2 * pad
    };
    const auto overlaps = [&](PixelBounds bounds) {
        return !isEmptyPixelBounds(intersectedPixelBounds(sampled, bounds));
    };
    for (const auto &damage : backdropDamage_) {
        if (damage.node < composition_.nodes.size() && !composition_.nodes[damage.node].live &&
            damage.node < previousLive_.size() && !previousLive_[damage.node]) {
            continue;
        }
        if (damage.node <= record.node && overlaps(damage.bounds)) {
            return false;
        }
    }
    // An earlier effect can read a later source through a mask, portal, or filter binding.
    // Preserve its normal invalidation if it could contribute to the captured pixels.
    for (NodeID node = 0; node < record.node; ++node) {
        if (nodes_[node].hasIndirectBackdropInput() && overlaps(frameBounds_[node]) && drawsVisibly(node)) {
            return false;
        }
    }
    return true;
}

const BackdropUpdate &
SceneSnapshot::updateBackdrops(double time, PixelBounds bounds, double renderScale, const void *target) {
    if (++backdropSeed_ == 0) {
        backdropSeed_ = 1;
    }
    backdropUpdate_.emplace(backdropLists_, backdropSeed_, time, bounds, target);
    backdropStates_.assign(layers_.size(), nullptr);
    for (NodeID node = layers_.size(); node-- > 0;) {
        if (!nodes_[node].capturesBackdrop) {
            continue;
        }
        auto backdrop = std::dynamic_pointer_cast<const BackdropLayer>(layers_[node]);
        if (!backdrop) {
            if (nodes_[node].drawsVibrantCoverage) {
                updateVibrantBackdrop(node, renderScale);
            }
            continue;
        }
        const auto state = backdropLists_.commitLayer(backdrop);
        backdropStates_[node] =
            backdropLists_.update(state, backdropSourceKey(node), !joinsBackdropGroups(node), backdropSeed_);
        const bool drawn = node < composition_.nodes.size() && composition_.nodes[node].live && !failed_[node] &&
                           drawsVisibly(node);
        ProjectionBounds box = geometry_[node].boundingBox;
        if (box.kind == ProjectionBoundsKind::Finite || box.kind == ProjectionBoundsKind::Empty) {
            std::optional<Rect> region = box.kind == ProjectionBoundsKind::Finite ? std::optional<Rect>(box.rect) : std::nullopt;
            if (const auto own = backdrop->getBounds(); own && backdrop->boundsAreVisible()) {
                region = united(region, standardized(*own));
            }
            if (region) {
                // The chain's domain over the region.
                Rect grown = *region;
                const FilterChain chain = prepareFilters(*backdrop);
                for (const auto &filterNode : chain.nodes) {
                    grown = FilterNode{&filterNode}.computeDod(grown, *backdrop);
                }
                box = {ProjectionBoundsKind::Finite, standardized(grown)};
            }
        }
        backdropUpdate_->prepareLayer(
            backdropStates_[node],
            *backdrop,
            backdropMemberProperties(*backdrop),
            node,
            backdropTransform(node, renderScale),
            box,
            drawn
        );
    }
    std::vector<NodeID> previousDrawOrder;
    if (backdropUpdate_->records().empty() && compositionChanged_) {
        firstAffectedDraws_.clear();
    } else if (
        !backdropUpdate_->records().empty() &&
        (compositionChanged_ || fullDamage_ || firstAffectedDraws_.size() != nodes_.size())
    ) {
        // A change can introduce or remove a reference. Cover both scopes on the transition frame.
        previousDrawOrder = std::move(firstAffectedDraws_);
        updateBackdropDrawOrder();
    }
    if (!fullDamage_ && !backdropDamage_.empty()) {
        for (const auto &record : backdropUpdate_->records()) {
            if (record.node < firstCompositionChange_ && sharedBackdropInputUnchanged(record, target)) {
                record.state->group->retainsSharedInput = true;
            }
        }
    }
    // The frame's damage reaches the groups it lies under; a group no damage reaches keeps its retained
    // buffer.
    if (fullDamage_) {
        backdropUpdate_->invalidateBackdrops(bounds, nullptr, 0);
    } else {
        for (const auto &rect : damage_.rects()) {
            NodeID first = noNode;
            bool matchedCulledOnly = false;
            if (!damage_.collapsed() && !backdropUpdate_->records().empty()) {
                for (const auto &damage : backdropDamage_) {
                    if (!isEmptyPixelBounds(intersectedPixelBounds(rect, damage.bounds))) {
                        if (damage.node < composition_.nodes.size() && !composition_.nodes[damage.node].live &&
                            damage.node < previousLive_.size() && !previousLive_[damage.node]) {
                            matchedCulledOnly = true;
                            continue;
                        }
                        first = std::min(first, firstAffectedDraws_[damage.node]);
                        if (previousDrawOrder.size() == nodes_.size()) {
                            first = std::min(first, previousDrawOrder[damage.node]);
                        }
                    }
                }
            }
            if (first == noNode && matchedCulledOnly) {
                continue;
            }
            backdropUpdate_->invalidateBackdrops(rect, nullptr, 0, first == noNode ? 0 : first);
        }
    }
    backdropUpdate_->addedAllContexts();
    return *backdropUpdate_;
}

const std::shared_ptr<BackdropState> &SceneSnapshot::backdropState(NodeID node) const {
    static const std::shared_ptr<BackdropState> none;
    return node < backdropStates_.size() ? backdropStates_[node] : none;
}

void SceneSnapshot::finishBackdropUpdate() {
    if (backdropUpdate_) {
        backdropUpdate_->finish();
        backdropUpdate_.reset();
    }
    backdropStates_.clear();
}

NodeID SceneSnapshot::resolveSource(const std::shared_ptr<Layer> &source, NodeID consumer) const {
    if (consumer >= scopes_.size()) {
        return nodeID(source);
    }
    const ResolvedSourceKey key{source.get(), consumer};
    if (const auto cached = resolvedSources_.find(key); cached != resolvedSources_.end()) {
        return cached->second;
    }
    const NodeID resolved = resolveSourceUncached(source, consumer);
    resolvedSources_.emplace(key, resolved);
    return resolved;
}

NodeID SceneSnapshot::resolveSourceUncached(const std::shared_ptr<Layer> &source, NodeID consumer) const {
    NodeID scope = scopes_[consumer];
    while (true) {
        for (NodeID node = 0; node < layers_.size(); ++node) {
            if (layers_[node] == source && scopes_[node] == scope) {
                return node;
            }
        }
        if (scope == noNode) {
            break;
        }
        const NodeID parent = nodes_[scope].parent;
        scope = parent == noNode ? noNode : scopes_[parent];
    }
    return noNode;
}

void SceneSnapshot::updateComposition(double opacityCullThreshold) {
    firstCompositionChange_ = composition_.valid ? noNode : 0;
    const auto previousBuilds = dependencyBuilds_;
    std::swap(composition_, conservativeComposition_);
    try {
        updateConservativeComposition();
    } catch (...) {
        std::swap(composition_, conservativeComposition_);
        throw;
    }
    std::swap(composition_, conservativeComposition_);
    const auto culled = culledSubtrees(opacityCullThreshold);
    firstCompositionChange_ = std::min(
        {firstCompositionChange_,
         firstChangedNode(previousCulled_, culled.culled),
         firstChangedNode(previousHiddenCulled_, culled.hidden),
         firstChangedNode(previousLayerHiddenCulled_, culled.layerHidden),
         firstChangedNode(previousSourceHidden_, sourceHidden_)}
    );
    compositionChanged_ =
        compositionChanged_ || previousBuilds != dependencyBuilds_ || firstCompositionChange_ != noNode;
    if (compositionChanged_ || !composition_.valid) {
        const auto previous = std::move(composition_.nodes);
        applyCompositionCulling(culled);
        // A later entry can change the way its parent composites earlier children.
        firstCompositionChange_ =
            std::min(firstCompositionChange_, firstChangedNode(previous, composition_.nodes));
        previousCulled_ = culled.culled;
        previousHiddenCulled_ = culled.hidden;
        previousLayerHiddenCulled_ = culled.layerHidden;
        previousSourceHidden_ = sourceHidden_;
    }
}

SceneSnapshot::CulledSubtrees SceneSnapshot::culledSubtrees(double threshold) const {
    const size_t count = nodes_.size();
    CulledSubtrees result;
    result.culled.assign(count, false);
    result.hidden.assign(count, false);
    result.layerHidden.assign(count, false);
    if (threshold < 0 || count == 0) {
        return result;
    }
    // Pre-order subtree intervals and reader extrema identify external readers in linear time.
    // Reader visibility does not weaken the guard: invisible readers retain their sources.
    std::vector<NodeID> ends(count), firstReader(count, noNode), lastReader(count, 0);
    std::vector<NodeID> firstPortalReader(count, noNode), lastPortalReader(count, 0);
    std::vector<bool> hasReader(count, false), hasPortalReader(count, false);
    for (const NodeID node : fieldAndPortalNodes_) {
        if (nodes_[node].replaysSource) {
            if (const auto source = static_cast<const PortalLayer &>(*layers_[node]).sourceLayer()) {
                const NodeID resolved = resolveSource(source, node);
                if (resolved < count) {
                    hasPortalReader[resolved] = true;
                    firstPortalReader[resolved] = std::min(firstPortalReader[resolved], node);
                    lastPortalReader[resolved] = std::max(lastPortalReader[resolved], node);
                }
            }
        }
    }
    for (const auto &binding : previousBindings_) {
        if (binding.source < count && binding.consumer < count) {
            hasReader[binding.source] = true;
            firstReader[binding.source] = std::min(firstReader[binding.source], binding.consumer);
            lastReader[binding.source] = std::max(lastReader[binding.source], binding.consumer);
        }
    }
    for (NodeID node = count; node-- > 0;) {
        ends[node] = node + 1;
        const auto includeChild = [&](NodeID child) {
            ends[node] = std::max(ends[node], ends[child]);
            hasPortalReader[node] = hasPortalReader[node] || hasPortalReader[child];
            firstPortalReader[node] = std::min(firstPortalReader[node], firstPortalReader[child]);
            lastPortalReader[node] = std::max(lastPortalReader[node], lastPortalReader[child]);
            hasReader[node] = hasReader[node] || hasReader[child];
            firstReader[node] = std::min(firstReader[node], firstReader[child]);
            lastReader[node] = std::max(lastReader[node], lastReader[child]);
        };
        const auto &entry = conservativeComposition_.nodes[node];
        for (const NodeID child : entry.children) {
            includeChild(child);
        }
        if (entry.mask != noNode) {
            includeChild(entry.mask);
        }
    }
    std::vector<double> inheritedOpacity(count, 1);
    for (NodeID node = 0; node < count; ++node) {
        const auto parent = nodes_[node].parent;
        if (parent != noNode && result.layerHidden[parent]) {
            result.layerHidden[node] = true;
            result.hidden[node] = true;
            result.culled[node] = true;
            continue;
        }
        const auto &layer = *layers_[node];
        const auto &entry = conservativeComposition_.nodes[node];
        const bool layerHidden = node != 0 && !layer.compositesInParent();
        const bool hidden = node != 0 && !compositesInParent(node);
        // Only a final opacity-pair operation proves the chain empty: a later filter may
        // add alpha, generate a field, or read another source and restore visible output.
        const auto &filters = layer.filters();
        const auto *pair =
            filters.empty() ? nullptr : dynamic_cast<const OpacityPairFilter *>(filters.back().get());
        const bool transparentOutput = pair && pair->producesTransparentOutput();
        const bool invisible = inheritedOpacity[node] * opacity(node) <= threshold || transparentOutput;
        const bool outsideReader =
            hasReader[node] && (firstReader[node] < node || lastReader[node] >= ends[node]);
        const bool outsidePortalReader =
            hasPortalReader[node] && (firstPortalReader[node] < node || lastPortalReader[node] >= ends[node]);
        const bool field = entry.route == RenderRoute::Field || nodes_[node].drawsField;
        // Projected backdrops use destination-dependent preparation and retain their subtree.
        const bool canCullBase =
            node != 0 && !field && !(entry.route == RenderRoute::Backdrop && entry.projected) &&
            layer.compositingMode() == CompositingMode::SourceOver && !outsideReader;
        if (canCullBase && layerHidden) {
            result.layerHidden[node] = true;
            result.hidden[node] = true;
            result.culled[node] = true;
            continue;
        }
        if (parent != noNode && result.hidden[parent]) {
            result.hidden[node] = true;
            result.culled[node] = true;
            continue;
        }
        if (canCullBase && hidden) {
            result.hidden[node] = true;
            result.culled[node] = true;
            continue;
        }
        if (parent != noNode && result.culled[parent]) {
            result.culled[node] = true;
            continue;
        }
        if (canCullBase && invisible && !outsidePortalReader) {
            result.culled[node] = true;
            continue;
        }
        const double childOpacity = entry.rastersOffscreen() ? 1 : inheritedOpacity[node] * opacity(node);
        for (const auto child : entry.children) {
            inheritedOpacity[child] = childOpacity;
        }
    }
    return result;
}

void SceneSnapshot::applyCompositionCulling(const CulledSubtrees &culled) {
    if (std::none_of(culled.culled.begin(), culled.culled.end(), [](bool value) { return value; })) {
        composition_ = conservativeComposition_;
    } else {
        composition_ = buildSceneComposition(nodes_, previousBindings_, culled.culled);
        const bool hasHidden =
            std::any_of(culled.hidden.begin(), culled.hidden.end(), [](bool value) { return value; });
        const bool hasLayerHidden =
            std::any_of(culled.layerHidden.begin(), culled.layerHidden.end(), [](bool value) { return value; });
        const bool hasOpacityCulling = culled.culled != culled.hidden;
        const bool hasInstanceOrOpacityCulling = culled.culled != culled.layerHidden;
        SceneComposition hiddenBaseline;
        if (hasOpacityCulling && hasHidden) {
            hiddenBaseline = buildSceneComposition(nodes_, previousBindings_, culled.hidden);
        }
        if (hasOpacityCulling) {
            // Removing a transparent entry must not move a rectilinear subtree between direct
            // drawing and projection. Structurally hidden subtrees (`!compositesInParent`, such as
            // a portal's hidden original source) are excluded from that baseline so they do not
            // keep live siblings projected.
            const auto &projectionBaseline = hasHidden ? hiddenBaseline.nodes : conservativeComposition_.nodes;
            for (NodeID node = 0; node < nodes_.size(); ++node) {
                auto &entry = composition_.nodes[node];
                const auto &previous = projectionBaseline[node];
                if (entry.live && entry.projected != previous.projected) {
                    entry.projected = previous.projected;
                    entry.mapped = previous.mapped;
                    entry.deferredProjection = ((!nodes_[node].capturesBackdrop && !nodes_[node].meshed) ||
                                                   meshReadsDestination(nodes_[node])) &&
                                               !nodes_[node].hasRasterizer && entry.projected &&
                                               entry.containsBackdrop && !nodes_[node].isolatesCompositing;
                    entry.deferredComposite = entry.route == RenderRoute::Backdrop ||
                                              (entry.route == RenderRoute::Offscreen && entry.containsBackdrop &&
                                                  (!entry.projected || entry.deferredProjection) &&
                                                  !nodes_[node].isolatesCompositing);
                }
            }
        }
        if (hasInstanceOrOpacityCulling) {
            // Removing a transparent or instance-hidden entry (`sourceHidden_`) must not change
            // the remaining pixels' rounded-clip coverage, group-opacity rounding or offscreen
            // raster-cache routing; layer-level `!compositesInParent` subtrees remain excluded.
            SceneComposition layerHiddenBaseline;
            const auto *routeBaseline = &conservativeComposition_.nodes;
            if (hasLayerHidden) {
                if (hasOpacityCulling && culled.layerHidden == culled.hidden) {
                    routeBaseline = &hiddenBaseline.nodes;
                } else {
                    layerHiddenBaseline = buildSceneComposition(nodes_, previousBindings_, culled.layerHidden);
                    routeBaseline = &layerHiddenBaseline.nodes;
                }
            }
            for (NodeID node = 0; node < nodes_.size(); ++node) {
                auto &entry = composition_.nodes[node];
                const auto &previous = (*routeBaseline)[node];
                if (entry.live && entry.route == RenderRoute::Direct &&
                    previous.route == RenderRoute::Offscreen) {
                    entry.route = RenderRoute::Offscreen;
                    entry.groupsOpacity = previous.groupsOpacity;
                    entry.deferredComposite = entry.containsBackdrop &&
                                              (!entry.projected || entry.deferredProjection) &&
                                              !nodes_[node].isolatesCompositing;
                }
            }
        }
        if (hasReferences_ || !previousBindings_.empty()) {
            propagateOutputBackdrops();
        }
        composition_.executionOrder.clear();
        for (const auto node : conservativeComposition_.executionOrder) {
            if (!culled.culled[node]) {
                composition_.executionOrder.push_back(node);
            }
        }
    }
}

void SceneSnapshot::propagateOutputBackdrops() {
    // Output captures propagate background demand through their consumer, not merely the
    // source's original placement. Preserve the existing conservative dependency semantics.
    for (const auto &use : outputUses_) {
        if (use.source != noNode && composition_.nodes[use.source].live &&
            composition_.nodes[use.consumer].live && composition_.nodes[use.source].containsBackdrop) {
            auto &consumer = composition_.nodes[use.consumer];
            consumer.containsBackdrop = true;
            consumer.route = RenderRoute::Offscreen;
            consumer.deferredComposite = true;
        }
    }
    for (NodeID node = nodes_.size(); node-- > 0;) {
        auto &entry = composition_.nodes[node];
        if (!entry.live) {
            continue;
        }
        for (const auto child : entry.children) {
            entry.containsBackdrop |=
                composition_.nodes[child].live && composition_.nodes[child].containsBackdrop;
        }
        entry.deferredProjection = ((!nodes_[node].capturesBackdrop && !nodes_[node].meshed) || meshReadsDestination(nodes_[node])) &&
                                   !nodes_[node].hasRasterizer && entry.projected && entry.containsBackdrop &&
                                   !nodes_[node].isolatesCompositing;
        if ((entry.route == RenderRoute::Offscreen || entry.route == RenderRoute::Field) &&
            entry.containsBackdrop && (!entry.projected || entry.deferredProjection)) {
            entry.deferredComposite = true;
        }
    }
}

void SceneSnapshot::updateConservativeComposition() {
    if (!recursivePortal_) {
        portalGate_.reset();
    }
    for (NodeID node = 0; node < layers_.size(); ++node) {
        if (!nodes_[node].drawsOutput) {
            continue;
        }
        const auto content = std::static_pointer_cast<LayerOutputContent>(layers_[node]->content());
        if (!content->output()) {
            continue;
        }
        hasReferences_ = true;
        const auto output = content->output();
        if (needsOutputUpdate && !needsOutputUpdate(output)) {
            continue;
        }
        NodeID source = noNode;
        for (NodeID candidate = 0; candidate < layers_.size(); ++candidate) {
            if (scopes_[candidate] == noNode && layers_[candidate] == output->sourceLayer()) {
                source = candidate;
                break;
            }
        }
        outputUses_.push_back({output, node, source});
        if (!output->requireSource(source != noNode)) {
            failed_[node] = true;
        }
    }

    std::vector<SourceBinding> bindings;
    bindings.reserve(filterSources_.size() + outputUses_.size());
    for (const auto &binding : filterSources_) {
        bindings.push_back({resolveSource(binding.source, binding.consumerNode), binding.consumerNode});
    }
    for (const auto &use : outputUses_) {
        bindings.push_back({use.source, use.consumer});
    }
    admitBackdropMeshes();
    admitOwnRoundedShapes();
    admitBlendingGroups();
    admitUnitScaleRestorations();
    admitCornerMasks(bindings);
    const auto first = bindings == previousBindings_ ? firstChangedNode(previousNodes_, nodes_) : 0;
    firstCompositionChange_ = std::min(firstCompositionChange_, first);
    compositionChanged_ = !composition_.valid || first != noNode;
    if (compositionChanged_) {
        composition_ = buildSceneComposition(nodes_, bindings);
        previousNodes_ = nodes_;
        previousBindings_ = bindings;
        dependenciesValid_ = false;
    }
    if (hasReferences_ || !bindings.empty()) {
        // The build below depends only on the nodes, the bindings and the failure flags at this
        // point, and it leaves the composition flags and execution order behind: a frame that
        // repeats the previous one reuses them and restores the flags the build produced.
        if (dependenciesValid_ && failed_ == previousFailedAtEntry_) {
            failed_ = previousFailedAfter_;
            updateSourceHiding();
            return;
        }
        previousFailedAtEntry_ = failed_;
        propagateOutputBackdrops();
        ++dependencyBuilds_;
        RenderDependencies dependencies;
        for (const auto &node : composition_.nodes) {
            dependencies.inputs.push_back(node.children);
            // The mask's entries are drawn when its layer is.
            if (node.mask != noNode) {
                dependencies.inputs.back().push_back(node.mask);
            }
        }
        for (size_t index = 0; index < bindings.size(); ++index) {
            if (composition_.bindings[index] == BindingStatus::Accepted) {
                dependencies.inputs[bindings[index].consumer].push_back(bindings[index].source);
            }
        }
        for (NodeID node = 0; node < nodes_.size(); ++node) {
            if (!nodes_[node].capturesBackdrop) {
                continue;
            }
            for (NodeID child = node; nodes_[child].parent != noNode; child = nodes_[child].parent) {
                for (NodeID sibling : composition_.nodes[nodes_[child].parent].children) {
                    if (sibling == child) {
                        break;
                    }
                    dependencies.inputs[node].push_back(sibling);
                }
                if (nodes_[nodes_[child].parent].isolatesCompositing) {
                    break;
                }
            }
        }
        for (NodeID node = 0; node < failed_.size(); ++node) {
            if (failed_[node]) {
                dependencies.inputs[node].push_back(noNode);
            }
        }
        auto ordered = orderRenderDependencies(dependencies);
        for (const auto &cycle : ordered.cycles) {
            for (NodeID node : cycle) {
                failed_[node] = true;
            }
            std::string chain = "render dependency cycle";
            for (NodeID node : cycle) {
                chain += " -> " + layers_[node]->name().value_or(std::to_string(node));
            }
            dependencyGate_.report(DiagnosticLevel::Error, "SceneSnapshot", chain);
        }
        if (ordered.cycles.empty()) {
            dependencyGate_.reset();
        }
        for (const auto &binding : bindings) {
            if (binding.consumer < failed_.size()) {
                failed_[binding.consumer] = failed_[binding.consumer] || ordered.failed[binding.consumer];
            }
        }
        composition_.executionOrder = std::move(ordered.executionOrder);
        // Failed aggregate nodes still compose their unaffected children and error entries.
        for (NodeID node = nodes_.size(); node-- > 0;) {
            if (ordered.failed[node]) {
                composition_.executionOrder.push_back(node);
            }
        }
        previousFailedAfter_ = failed_;
        dependenciesValid_ = true;
    } else {
        dependenciesValid_ = false;
    }
    updateSourceHiding();
}

void SceneSnapshot::updateSourceHiding() {
    std::unordered_set<const Layer *> hiddenInOtherPortals;
    auto invalid = failed_;
    for (NodeID node = layers_.size(); node-- > 0;) {
        const auto parent = nodes_[node].parent;
        if (parent != noNode && invalid[node]) {
            invalid[parent] = true;
        }
    }
    std::fill(sourceHidden_.begin(), sourceHidden_.end(), false);
    for (const NodeID owner : fieldAndPortalNodes_) {
        if (!nodes_[owner].replaysSource) {
            continue;
        }
        const auto *portal = static_cast<const PortalLayer *>(layers_[owner].get());
        if (invalid[owner] || !portal->hidesSourceLayer() || unresolvedPortalSources_[owner]) {
            continue;
        }
        if (const auto source = portal->sourceLayer()) {
            // Match source bindings: prefer the current replay scope, then its
            // enclosing scopes. The portal's own replay is a separate input.
            const auto placement = resolveSource(source, owner);
            if (placement != noNode && placement != 0 && !replayRoot(placement)) {
                sourceHidden_[placement] = true;
            }
            if (portal->hidesSourceLayerInOtherPortals()) {
                hiddenInOtherPortals.insert(source.get());
            }
        }
    }
    for (NodeID node = 1; node < layers_.size(); ++node) {
        // Direct source roots remain available to every explicit consumer.
        if (scopes_[node] != noNode && !replayRoot(node) &&
            hiddenInOtherPortals.contains(layers_[node].get())) {
            sourceHidden_[node] = true;
        }
    }
}

void SceneSnapshot::prepareRasterCaching(bool enabled, std::span<const NodeID> excludedNodes) {
    const size_t count = layers_.size();
    rasterCacheStates_.assign(count, {});
    std::vector<bool> reusable(count, enabled);
    for (NodeID node : excludedNodes) {
        if (node < count && composition_.nodes[node].live) {
            reusable[node] = false;
        }
    }
    // Pre-order intervals make dependency closure a linear summary. A producer may cache
    // its own output; an ancestor may suppress it only if all its readers are inside too.
    std::vector<NodeID> ends(count), sourceMin(count, noNode), sourceMax(count, 0);
    std::vector<NodeID> readerMin(count, noNode), readerMax(count, 0);
    const auto include = [](NodeID &low, NodeID &high, NodeID value) {
        low = std::min(low, value);
        high = std::max(high, value);
    };
    const auto binding = [&](NodeID source, NodeID consumer) {
        if (consumer >= count || !composition_.nodes[consumer].live) {
            return;
        }
        if (source >= count || !composition_.nodes[source].live) {
            reusable[consumer] = false;
            return;
        }
        include(sourceMin[consumer], sourceMax[consumer], source);
        include(readerMin[source], readerMax[source], consumer);
    };
    for (const auto &reference : filterSources_) {
        binding(resolveSource(reference.source, reference.consumerNode), reference.consumerNode);
    }
    for (const auto &use : outputUses_) {
        binding(use.source, use.consumer);
    }
    for (NodeID node = count; node-- > 0;) {
        const auto &entry = composition_.nodes[node];
        auto &state = rasterCacheStates_[node];
        ends[node] = node + 1;
        // Layer-keyed rasters also distinguish execution-instance hiding and dead children.
        uint64_t signature = 1469598103934665603ull;
        const auto mix = [&](uint64_t value) { signature = (signature ^ value) * 1099511628211ull; };
        mix(layers_[node]->renderID());
        mix(entry.live);
        mix(entry.mapped);
        mix(sourceHidden_[node]);
        NodeID descendantReaderMin = noNode, descendantReaderMax = 0;
        bool deterministic = reusable[node] && !failed_[node] && !entry.containsBackdrop;
        for (const auto &filter : layers_[node]->filters()) {
            deterministic = deterministic && filter->allowsRasterCaching();
            state.readsTargetPixelGrid = state.readsTargetPixelGrid || filter->readsTargetPixelGrid();
        }
        auto drawnChildren = entry.children;
        if (entry.mask != noNode) {
            drawnChildren.push_back(entry.mask);
        }
        for (NodeID child : drawnChildren) {
            ends[node] = std::max(ends[node], ends[child]);
            mix(rasterCacheStates_[child].routingSignature);
            if (!composition_.nodes[child].live) {
                continue;
            }
            deterministic = deterministic && rasterCacheStates_[child].reusable;
            state.readsTargetPixelGrid =
                state.readsTargetPixelGrid || rasterCacheStates_[child].readsTargetPixelGrid;
            if (sourceMin[child] != noNode) {
                include(sourceMin[node], sourceMax[node], sourceMin[child]);
                include(sourceMin[node], sourceMax[node], sourceMax[child]);
            }
            if (readerMin[child] != noNode) {
                include(descendantReaderMin, descendantReaderMax, readerMin[child]);
                include(descendantReaderMin, descendantReaderMax, readerMax[child]);
            }
        }
        const bool readsInside =
            sourceMin[node] == noNode || (sourceMin[node] >= node && sourceMax[node] < ends[node]);
        const bool readersInside = descendantReaderMin == noNode ||
            (descendantReaderMin >= node && descendantReaderMax < ends[node]);
        if (descendantReaderMin != noNode) {
            include(readerMin[node], readerMax[node], descendantReaderMin);
            include(readerMin[node], readerMax[node], descendantReaderMax);
        }
        state.reusable = deterministic;
        // An SDF field is retained only by its element group, never as a standalone layer raster;
        // an enclosing raster that contains it may still be cached.
        state.eligible = entry.live && deterministic && readsInside && readersInside && entry.route != RenderRoute::Field;
        state.revision = layers_[node]->rasterRevision();
        state.routingSignature = signature;
    }
}

} // namespace ipr::rendering
