//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Diagnostics/Diagnostics.h"
#include "Rendering/BackdropUpdate.h"
#include "Rendering/DamageRegion.h"
#include <unordered_set>
#include <map>
#include "Rendering/SceneComposition.h"
#include "Rendering/LayerGeometry.h"
#include "Rendering/PortalReplay.h"
#include "Scene/Layer.h"
#include "Scene/LayerOutput.h"
#include <unordered_map>
#include <span>
#include <string>
#include <vector>

namespace ipr::rendering {

class RenderTree;

// Frame-local layer identity and source declarations, with reusable composition.
// Append in pre-order around content preparation; publish content availability in post-order.
class SceneSnapshot {
public:
    struct FilterSource {
        std::shared_ptr<Layer> source;
        std::shared_ptr<Layer> consumer;
        std::shared_ptr<Filter> filter;
        NodeID consumerNode = noNode;
    };

    struct RasterCacheState {
        uint64_t revision = 0;
        bool eligible = false;
        /// Deterministic subtree content, independent of whether its references are closed here.
        bool reusable = true;
        /// Non-monotonic hash of this execution instance and its descendants.
        uint64_t routingSignature = 0;
        /// Whether a filter of the layer or a live descendant reads the target's pixel grid
        /// (`Filter::readsTargetPixelGrid`).
        bool readsTargetPixelGrid = false;
    };

    struct LayerGeometryResult {
        ProjectionBounds boundingBox;
        ProjectionBounds contentRect;
        NodeID node;
        bool cropsBackdropOutput;
        /// The box the layer's own surface needs when it is less than the bounding box
        /// (`LayerGeometry::rasterBox`: an image shadow draws outside it).
        std::optional<Rect> rasterBox;
        /// The domain the layer's filter chain reads (`LayerGeometry::filterInputBox`).
        std::optional<Rect> filterInputBox;
    };
    using PrepareContent = std::function<ProjectionBounds(const std::shared_ptr<Layer> &)>;
    /// Content preparation told the node it prepares, for backends that keep per-node results.
    using PrepareNodeContent = std::function<ProjectionBounds(const std::shared_ptr<Layer> &, NodeID)>;
    using FinishLayer = std::function<void(const std::shared_ptr<Layer> &, const LayerGeometryResult &)>;

    struct OutputUse {
        std::shared_ptr<LayerOutput> output;
        NodeID consumer;
        NodeID source;
    };
    std::function<bool(const std::shared_ptr<LayerOutput> &)> needsOutputUpdate;
    const auto &outputUses() const { return outputUses_; }
    void beginFrame();
    /// Starts a frame that may reuse the previous frame's node table (`prepareLayersIncrementally`).
    void beginIncrementalFrame();
    /// Ends the frame's strong references to its layers; the node table keeps weak ones.
    void releaseFrame();
    // Capture routing before preparing content, then finalize geometry after children.
    // Backends supply only content preparation and consume the completed geometry.
    void prepareLayers(const std::shared_ptr<Layer> &root, const PrepareContent &prepareContent, const FinishLayer &finishLayer, double renderScale = 1);

    /// Records a change delivered by the root's rendering observers for the next
    /// `prepareLayersIncrementally`.
    void noteChange(const Layer &changed, LayerChange change);

    /// Prepares the frame from the previous node table when no change since that frame altered
    /// which layers are instances or where they sit: hierarchy and attachment changes, a changed
    /// layer without an instance, an instance released since, a different root or scale, and
    /// `IPR_SCENE_FULL_REBUILD=1` rebuild the table as `prepareLayers` does. Otherwise only the
    /// instances of changed layers, and those of layers whose content is another layer's output,
    /// prepare their content again and recompute their flags and local geometry; each recomputed
    /// node recomputes its parent until an ancestor's extent is unchanged and the ancestor had no
    /// change of its own. `finishLayer` is called for the recomputed nodes only: the backend keeps
    /// the previous results of the others. Returns whether the table was reused.
    bool prepareLayersIncrementally(const std::shared_ptr<Layer> &root, const PrepareNodeContent &prepareContent, const FinishLayer &finishLayer, double renderScale);

    /// The nodes the last `prepareLayersIncrementally` recomputed; every node after a rebuild.
    size_t recomputedNodes() const { return recomputedNodes_; }

    const DamageRegion &damage() const { return damage_; }
    /// Whether the whole frame is damaged.
    bool fullDamage() const { return fullDamage_;
    }

    /// Redraw the prepared scene, including captures, when a renderer-owned representation changes.
    void damagePreparedFrame();

    /// Redraw `node` and its filter, output, and portal consumers when its renderer-owned
    /// representation changes (such as an SDF field moving between analytic and retained forms).
    void damagePreparedNode(NodeID node);

    /// Makes the next preparation damage the whole frame, keeping the node table: content the
    /// scene does not track may have changed.
    void invalidateWholeFrame() { wholeFrameInvalidated_ = true; }
    /// The frame's pixel extent: the root's bounds at the last preparation's scale.
    PixelBounds frameExtent() const { return frameExtent_; }
    /// The bounds `node` was last prepared with, in the frame's pixels; empty for a node that
    /// draws nothing.
    PixelBounds frameBounds(NodeID node) const { return node < frameBounds_.size() ? frameBounds_[node] : PixelBounds{}; }

    /// `IPR_SCENE_VERIFY=1`: compares the prepared node table, flags and geometry with a full walk
    /// of `root` into a scratch snapshot, calling `prepareContent` for every layer of it. Returns a
    /// description of each difference. Supplying a threshold also compares effective composition
    /// after routing, including visibility, source hiding, failures and execution order.
    std::vector<std::string> verifyAgainstFullWalk(
        const std::shared_ptr<Layer> &root,
        const PrepareNodeContent &prepareContent,
        double renderScale,
        std::optional<double> opacityCullThreshold = {}
    ) const;

    /// The retained geometry of `node` from the last preparation.
    const LayerGeometryResult &geometry(NodeID node) const { return geometry_.at(node); }

    /// Every instance of `layer` in the node table: its own placement and each portal replay.
    std::span<const NodeID> instances(const Layer &layer) const;

    /// One past the last node of `node`'s subtree: nodes are numbered in pre-order, so the
    /// subtree is the range [node, subtreeEnd(node)).
    NodeID subtreeEnd(NodeID node) const;

    /// Field and portal instances in draw order, including instances reached through a replay.
    std::span<const NodeID> fieldAndPortalNodes() const { return fieldAndPortalNodes_; }

    NodeID appendLayer(const std::shared_ptr<Layer> &layer, NodeID parent);

    void setHasContent(NodeID node, bool hasContent) {
        nodes_.at(node).hasContent = hasContent;
    }

    /// A negative threshold preserves all production; zero removes only transparent color.
    void updateComposition(double opacityCullThreshold = -1);
    // Backend preparation supplies nodes that cannot reuse a raster (for example,
    // unsupported fields or standalone textures). Policy and revisions remain common.
    void prepareRasterCaching(bool enabled, std::span<const NodeID> excludedNodes);
    bool hasRasterCacheState(NodeID node) const { return node < rasterCacheStates_.size(); }
    const RasterCacheState &rasterCacheState(NodeID node) const { return rasterCacheStates_[node]; }
    /// The node's raster cannot be cached this frame: its own content failed.
    void markRasterCacheIneligible(NodeID node) {
        rasterCacheStates_[node].eligible = false;
        rasterCacheStates_[node].reusable = false;
    }

    /// Execution failures and non-deterministic child content exclude the parent. A child's
    /// external references alone do not: those references may be internal to the parent.
    void inheritRasterCacheEligibility(NodeID parent, NodeID child, bool childEntryFailed) {
        if (childEntryFailed || !rasterCacheStates_[child].reusable) {
            markRasterCacheIneligible(parent);
        }
    }
    /// A pointwise filter can composite directly only when its local result is unobserved.
    bool canCompositeBackdropFilter(NodeID node) const;

    /// A downstream operation needs effect pixels rather than the retained SDF input.
    /// Ordinary SDF effects draw on the destination; filters, published output and projection consume a surface.
    bool retainsSDFEffect(NodeID node) const;

    bool retainsSDFEffectForOpacity(NodeID node) const;

    /// Unretained SDF consumers and their input field use the destination's pixel grid.
    bool drawsSDFEffectInDestination(NodeID node) const;

    /// A direct ordinary layer applies its rounded clip around its complete contents;
    /// synthetic background children belong to their owning layer's render node.
    bool appliesRoundedClipAfterContents(NodeID node) const;

    /// A rounded-clip container whose drawn parts each carry the rounded shape: a background, or
    /// content alone (`SceneNode::drawsOwnRoundedShapes`).
    bool drawsOwnRoundedShapes(NodeID node) const {
        return node < nodes_.size() && nodes_[node].drawsOwnRoundedShapes;
    }

    /// Display routing is instance-local; source production remains independent.
    /// A portal's replay root inherits the source's `compositesInParent` state.
    bool compositesInParent(NodeID node) const {
        return !sourceHidden_[node] && layers_[node]->compositesInParent();
    }

    /// Whether `node` draws visibly with positive opacity (neither it nor an enclosing compositing
    /// ancestor is transparent or excluded from parent drawing). A backdrop group captures at its
    /// first visibly drawn member; hidden or excluded instances remain available to filter sources
    /// and layer outputs.
    bool drawsVisibly(NodeID node) const {
        for (NodeID current = node; current < nodes_.size(); current = nodes_[current].parent) {
            if (!(opacity(current) > 0)) {
                return false;
            }
            if (current != 0 && !compositesInParent(current)) {
                return current < composition_.nodes.size() && composition_.nodes[current].hasConsumers;
            }
        }
        return true;
    }

    bool replayRoot(NodeID node) const { return replayRoots_[node]; }

    size_t instanceCount(const Layer *layer) const {
        const auto found = instances_.find(layer);
        return found == instances_.end() ? 0 : found->second.size();
    }

    /// The placement a portal gives its replay root (`portalReplayPlacement`); null for other nodes.
    const std::optional<ReplayPlacement> &replayPlacement(NodeID node) const {
        return replayPlacements_[node];
    }

    /// The instance's geometry in its parent's space: its layer's, or for a portal's replay root the
    /// layer's with the replay's position, anchor point, transform and opacity
    /// (`replayPlacement`). Every rendering policy that places or fades a node reads these.
    Transform3D geometryTransform(NodeID node) const {
        const auto &replay = replayPlacements_[node];
        return replay ? replayGeometryTransform(*layers_[node], *replay) : layers_[node]->geometryTransform();
    }

    Point position(NodeID node) const {
        const auto &replay = replayPlacements_[node];
        return replay ? replay->position : layers_[node]->position();
    }

    /// `Layer::anchor` of the instance: its anchor point in its bounds.
    Point anchor(NodeID node) const {
        const auto &replay = replayPlacements_[node];
        return replay ? replayAnchor(*layers_[node], *replay) : layers_[node]->anchor();
    }

    /// `Layer::layoutOrigin` of the instance.
    Point layoutOrigin(NodeID node) const {
        const auto &replay = replayPlacements_[node];
        return replay ? replayLayoutOrigin(*layers_[node], *replay) : layers_[node]->layoutOrigin();
    }

    double opacity(NodeID node) const {
        const auto &replay = replayPlacements_[node];
        return replay ? replay->opacity : layers_[node]->opacity();
    }

    /// The mapping of the instance's space into its parent's, as `LayerGeometry::includeSublayer` maps
    /// a sublayer's bounding box: its layout origin without a transform, its projection otherwise.
    ProjectionMatrix sublayerProjection(NodeID node) const;
    /// What a meshed node covers in its superlayer's space (`meshedLayerFrame` over its drawn extent and its
    /// placement); null for a node without a mesh.
    std::optional<ProjectionBounds> meshedFrame(NodeID node) const;
    bool joinsBackdropGroups(NodeID node) const;
    const BackdropUpdate &updateBackdrops(double time, PixelBounds bounds, double renderScale, const void *target);

    /// The state `node` draws with in this update; null for other nodes.
    const std::shared_ptr<BackdropState> &backdropState(NodeID node) const;

    /// The update `updateBackdrops` began, until `finishBackdropUpdate`; null outside a frame.
    const BackdropUpdate *backdropUpdate() const { return backdropUpdate_ ? &*backdropUpdate_ : nullptr; }

    /// The portals whose replays enclose `node`, outermost first, by render identity.
    BackdropSourceKey backdropSourceKey(NodeID node) const;

    /// Finish the backdrop update and collect inactive backdrop states.
    void finishBackdropUpdate();

    BackdropLists &backdropLists() { return backdropLists_; }
    const BackdropLists &backdropLists() const { return backdropLists_; }
    bool failed(NodeID node) const { return failed_[node]; }
    NodeID resolveSource(const std::shared_ptr<Layer> &source, NodeID consumer) const;
    NodeID resolveSourceUncached(const std::shared_ptr<Layer> &source, NodeID consumer) const;
    NodeID nodeID(const std::shared_ptr<Layer> &layer) const;
    /// The execution instance `node` composites into; `noNode` for the root.
    NodeID parentNode(NodeID node) const {
        return node < nodes_.size() ? nodes_[node].parent : noNode;
    }
    const auto &layers() const { return layers_; }
    const auto &filterSources() const { return filterSources_; }
    /// The render tree the snapshot's layers belong to under scene commits, which filter sources
    /// resolve against (`resolvedSourceLayers`); null when frames draw the model.
    void setRenderTree(const RenderTree *tree) { renderTree_ = tree; }
    const RenderTree *renderTree() const { return renderTree_; }
    const SceneComposition &composition() const { return composition_; }
    /// Why the node renders into a pass of its own; see `offscreenReason`.
    RenderPassReason passReason(NodeID node) const { return offscreenReason(nodes_.at(node), composition_.nodes.at(node)); }
    /// The preparation record of every node, in pre-order.
    const std::vector<SceneNode> &nodes() const { return nodes_; }
    bool compositionChanged() const { return compositionChanged_; }
    /// Monotonic count of dependency-graph rebuilds; renderers report the per-frame delta.
    uint64_t dependencyBuilds() const { return dependencyBuilds_; }

private:
/// `updateBackdrops` for a node of a layer drawing a vibrant colour matrix over its coverage.
void updateVibrantBackdrop(NodeID node, double renderScale);

/// The layers drawn inside a node, in the order its geometry includes them.
struct NodeChildren {
    NodeID background = noNode;
    NodeID source = noNode;
    std::vector<NodeID> sublayers;
    /// The layer's mask, prepared after the sublayers (`Layer::mask`).
    NodeID mask = noNode;
};

    void clearNodeTable();
    /// The flags of `layer`'s node that the walk derives from the layer alone.
    /// `replay` is the placement of a portal's replay root.
    static SceneNode nodeFlags(const Layer &layer, NodeID parent, const ReplayPlacement *replay = nullptr);
    /// Whether `node`'s layer still has the children the table recorded.
    bool childrenMatch(NodeID node) const;
    /// Folds `node`'s content rect with its children's retained bounding boxes, as the walk does
    /// after the children. Returns the result without storing it.
    LayerGeometryResult localGeometry(NodeID node, ProjectionBounds contentRect, double renderScale) const;
    /// Rebuilds `filterSources_` from the table's layers.
    void collectFilterSources();
    void walkLayers(const std::shared_ptr<Layer> &root, const PrepareNodeContent &prepareContent, const FinishLayer &finishLayer, double renderScale);
    /// Whether a portal finds `source` at this point of the walk: an entered layer of any open
    /// replay scope, or a layer outside the walked tree.
    bool sourceEntered(const Layer &source) const;

    ProjectionBounds prepareLayer(
        const std::shared_ptr<Layer> &layer,
        NodeID parent,
        const PrepareNodeContent &prepareContent,
        const FinishLayer &finishLayer,
        double renderScale,
        const std::optional<ReplayPlacement> &replay = std::nullopt
    );
    /// The placement of the replay `portal` gives `source` (`portalReplayPlacement`) from the table's
    /// nodes up to `portal` and the source's placement: the source in `portal`'s replay scope, then in
    /// each enclosing scope, as `resolveSource` finds it, reached through the model's superlayers from
    /// that scope's root. `portal` and its ancestors must be in the table.
    ReplayPlacement replayPlacementForPortal(NodeID portal, const Layer &source) const;
    /// Recomputes every replay root's placement in pre-order; returns the replay roots whose placement
    /// changed (an ancestor, the source or its ancestors moved).
    std::vector<NodeID> updateReplayPlacements();
    struct CulledSubtrees {
        std::vector<bool> culled;
        std::vector<bool> hidden;
        std::vector<bool> layerHidden;
    };

    void updateSourceHiding();
    void updateConservativeComposition();
    void propagateOutputBackdrops();
    CulledSubtrees culledSubtrees(double threshold) const;
    void applyCompositionCulling(const CulledSubtrees &culled);
    /// Whether an entry that reads the destination (a backdrop, a layer output, a compositing mode
    /// other than source-over; not a group that holds one, which reads its own surface) reaches a corner of `node`'s rounded clip that two or more of its
    /// entries reach, under `composition`'s routes.
    bool readerReachesMaskedCorner(NodeID node, const SceneComposition &composition) const;
    /// Routes the rounded-clip containers whose masked corner a destination reader reaches in place
    /// (`SceneNode::masksCornersInPlace`).
    void admitCornerMasks(const std::vector<SourceBinding> &bindings);
    /// Marks the rounded-clip containers whose drawn parts each carry the rounded shape
    /// (`SceneNode::drawsOwnRoundedShapes`).
    void admitOwnRoundedShapes();
    /// Marks the lone backdrops whose mesh is drawn through their capture (`SceneNode::drawsBackdropMesh`,
    /// `drawsMeshThroughBackdrop`); every other node with a valid mesh is `meshed`.
    void admitBackdropMeshes();
    /// Whether `node` is drawn as a group because a sublayer blends inside it (`SceneNode::groupsBlending`).
    bool drawsBlendingGroup(NodeID node) const;
    /// Marks the nodes `drawsBlendingGroup` draws as groups (`SceneNode::groupsBlending`).
    void admitBlendingGroups();
    /// Marks rectilinear transforms whose accumulated scale returns from non-unit to `(1, 1)`
    /// (`SceneNode::restoresUnitScale`).
    void admitUnitScaleRestorations();

    BackdropLists backdropLists_;
    /// The states this update's backdrop nodes draw with, by node.
    std::vector<std::shared_ptr<BackdropState>> backdropStates_;
    uint32_t backdropSeed_ = 0;
    std::optional<BackdropUpdate> backdropUpdate_;
    DiagnosticGate portalGate_;
    DiagnosticGate dependencyGate_;
    bool recursivePortal_ = false;
    std::vector<OutputUse> outputUses_;
    bool hasReferences_ = false;
    std::vector<bool> replayRoots_;
    std::vector<std::optional<ReplayPlacement>> replayPlacements_;
    std::vector<bool> sourceHidden_;
    std::vector<bool> failed_;
    std::vector<NodeID> scopes_;
    std::vector<const Layer *> activeLayers_;
    std::vector<std::unordered_set<const Layer *>> enteredLayers_;
    /// Portals whose source the walk had not entered, by node: they replay nothing and hide nothing.
    std::vector<bool> unresolvedPortalSources_;
    std::vector<SceneNode> nodes_;
    std::vector<std::shared_ptr<Layer>> layers_;
    std::unordered_map<const Layer *, NodeID> nodeIDs_;
    std::vector<FilterSource> filterSources_;
    const RenderTree *renderTree_ = nullptr;
    SceneComposition composition_;
    /// Retains the original dependency/failure semantics before visibility affects routing.
    SceneComposition conservativeComposition_;
    std::vector<bool> previousCulled_;
    std::vector<bool> previousHiddenCulled_;
    std::vector<bool> previousLayerHiddenCulled_;
    std::vector<bool> previousSourceHidden_;
    std::vector<bool> previousLive_;
    std::vector<RasterCacheState> rasterCacheStates_;
    std::vector<SceneNode> previousNodes_;
    std::vector<SourceBinding> previousBindings_;
    /// The failure flags the last dependency build saw on entry and left behind; a frame with
    /// the same nodes, bindings and entry flags reuses the build (and its resulting flags).
    std::vector<bool> previousFailedAtEntry_;
    std::vector<bool> previousFailedAfter_;
    bool dependenciesValid_ = false;
    struct ResolvedSourceKey {
        const Layer *source;
        NodeID consumer;
        bool operator==(const ResolvedSourceKey &) const = default;
    };
    struct ResolvedSourceKeyHash {
        size_t operator()(const ResolvedSourceKey &key) const noexcept {
            return std::hash<const void *>()(key.source) ^ (std::hash<NodeID>()(key.consumer) << 1);
        }
    };
    /// Source resolutions of this frame; resolution walks the scope chain over every node.
    mutable std::unordered_map<ResolvedSourceKey, NodeID, ResolvedSourceKeyHash> resolvedSources_;
    bool compositionChanged_ = false;
    /// The first node whose visibility, routing or dependencies may have changed this frame.
    NodeID firstCompositionChange_ = 0;
    uint64_t dependencyBuilds_ = 0;

    // The node table kept between frames. `walkNodes_`, `walkFailed_` and `walkHasReferences_`
    // are the walk's results before `updateComposition` adjusts them.
    std::vector<NodeChildren> children_;
    std::vector<LayerGeometryResult> geometry_;
    std::vector<SceneNode> walkNodes_;
    std::vector<bool> walkFailed_;
    bool walkHasReferences_ = false;
    std::vector<std::weak_ptr<Layer>> retainedLayers_;
    std::unordered_map<const Layer *, std::vector<NodeID>> instances_;
    /// Nodes whose content is another layer's output: its size follows the source, whose changes
    /// are not delivered as changes of the consumer.
    std::vector<NodeID> outputContentNodes_;
    std::vector<NodeID> fieldAndPortalNodes_;
    /// The output content nodes prepared again only because their content is another layer's output
    /// (`outputContentNodes_`), not because they changed: damaged only when their source's subtree is.
    std::vector<bool> outputOnlyChanges_;
    std::unordered_map<const Layer *, uint8_t> pendingChanges_;
    bool rebuildPending_ = true;
    bool tableRetained_ = false;
    const Layer *retainedRoot_ = nullptr;
    double retainedScale_ = 0;
    size_t recomputedNodes_ = 0;
    std::vector<PixelBounds> frameBounds_;
    std::vector<ProjectionMatrix> frameTransforms_;

    struct BackdropDamage {
        NodeID node;
        PixelBounds bounds;
    };

    std::vector<BackdropDamage> backdropDamage_;

    /// Earliest paint that can change with an instance, including masks, shared sources and replay.
    std::vector<NodeID> firstAffectedDraws_;

    void updateBackdropDrawOrder();

    bool sharedBackdropInputUnchanged(const BackdropRecord &record, const void *target) const;

    ProjectionMatrix backdropTransform(NodeID node, double renderScale) const;

    DamageRegion damage_;
    bool fullDamage_ = true;
    bool wholeFrameInvalidated_ = false;
    PixelBounds frameExtent_;
    /// Recomputes every node's frame bounds from the node table and its geometry.
    void updateFrameBounds(const Layer &root, double renderScale);
    /// The damage of a frame whose node table was rebuilt: the whole frame.
    void damageWholeFrame(const Layer &root, double renderScale);
    /// The damage of a frame prepared from the retained table: `changes` holds each node's change
    /// bits, `previousBounds` the frame bounds before this preparation.
    void damageChangedNodes(const std::vector<uint8_t> &changes, const std::vector<PixelBounds> &previousBounds);
};

/// `IPR_SCENE_FULL_REBUILD=1` rebuilds the node table every frame.
bool sceneFullRebuildRequested();

/// `IPR_SCENE_VERIFY=1` compares every incremental preparation with a full walk.
bool sceneVerificationEnabled();

void setSceneVerificationEnabled(bool enabled);

/// Differences scene verification found in this process; tests require it to stay zero.
uint64_t sceneVerificationFailures();

void recordSceneVerificationFailures(uint64_t count);

} // namespace ipr::rendering
