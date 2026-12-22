//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameMetrics.h"
#include "Rendering/TransformClass.h"
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace ipr::rendering {

using NodeID = size_t;
constexpr NodeID noNode = std::numeric_limits<NodeID>::max();

/// Value snapshot in tree pre-order. Every non-root parent precedes its children.
/// IDs are frame-local indices, not durable identities for a raster cache.
struct SceneNode {
    NodeID parent = noNode;
    bool hasContent = false;
    /// The layer draws a gradient fill over its bounds (`GradientLayer::drawsGradient`), an entry of its
    /// own between its background and its content (`FrameBuilder::appendGradientContents`).
    bool hasGradient = false;
    /// Explicit path/bounds shadow is a separate layer content contribution.
    bool hasShadow = false;
    /// The layer casts an image shadow (`layerHasImageShadow`, inverted or not), requiring its
    /// rendered alpha to be drawn into a surface for blurring.
    bool hasImageShadow = false;
    /// The layer's prepared filter chain has a node (`rendering::prepareFilters`).
    bool hasFilters = false;
    /// Filter chain properties consulted when routing offscreen work.
    bool filtersNotOpacityCommutative = false;
    bool filtersNotPerChannel = false;
    bool hasRasterizer = false;
    /// The layer reads the target beneath it: a backdrop layer, or a layer that draws a vibrant
    /// colour matrix over its coverage (`drawsVibrantCoverage`).
    bool capturesBackdrop = false;
    /// An ordinary layer whose only filter is a vibrant colour matrix (`vibrantCoverageFilter`): its
    /// own content and sublayers are the filter's coverage, not drawn over its result, and the filter
    /// maps what lies beneath the layer.
    bool drawsVibrantCoverage = false;
    /// The class of the instance's geometry transform (a replay root's is its replay placement's).
    TransformClass transformClass = TransformClass::Identity;
    /// A rectilinear transform that cancels its ancestors' rectilinear scales back to unit scale
    /// `(1, 1)`, so its subtree draws under a pure translation when no enclosing ancestor resets
    /// the mapping to layer space.
    bool restoresUnitScale = false;
    bool replaysSource = false;
    bool translucent = false;
    bool blendsSubtree = false;
    bool isolatesCompositing = false;
    /// A sublayer composites with a mode other than source over and the layer allows group blending:
    /// the layer is drawn as a group, so that the blend reaches only what the layer draws
    /// (`SceneSnapshot::admitBlendingGroups`). Unlike `isolatesCompositing` it sets no backdrop capture
    /// scope: a backdrop in the group captures as in any other group.
    bool groupsBlending = false;
    bool clipsRoundedBounds = false;
    bool bracketsRoundedClip = false;
    /// A rounded-clip container IPR's own policy draws in place with its corners masked: an entry
    /// that reads the destination reaches a corner that two or more of its entries reach
    /// (`SceneSnapshot::admitCornerMasks`). Any other rounded-clip container that does not bracket
    /// its clip and has more than one entry is drawn into its own surface.
    bool masksCornersInPlace = false;
    bool drawsOwnRoundedShapes = false;
    /// The layer's result is a distance field: an SDF layer, or a filter of it produces one.
    bool drawsField = false;
    /// The layer's content is another layer's output (`LayerOutputContent`).
    bool drawsOutput = false;
    /// The layer minifies its content trilinearly, which needs a mip chain under a minifying scale.
    /// Such a layer keeps its container projected. Before admitting it under a mapping,
    /// `LayerRenderer::prepareStandaloneResourcesForLayer` must size a standalone image texture with
    /// the mapping's scale; it sizes it from the content rect at the render scale alone.
    bool minifiesTrilinearly = false;
    /// The layer antialiases its edges (`allowsEdgeAntialiasing` with at least one edge bit set).
    bool antialiasesEdges = false;
    /// Every filter of the layer carries an axis-aligned scale (`Filter::carriesAxisScale`); true
    /// without filters.
    bool filtersCarryAxisScale = true;
    /// The layer has a valid mesh transform (`drawnMeshTransform`) and draws its subtree into an
    /// offscreen group surface before applying the mesh. False when `drawsBackdropMesh` is true.
    bool meshed = false;
    /// A lone backdrop draws its capture through the mesh in the destination context.
    bool drawsBackdropMesh = false;
    /// The layer has a mask (`Layer::mask`): its result is drawn into a surface and multiplied by
    /// the mask surface's alpha.
    bool hasMask = false;
    /// The mask's complement masks the layer (`Layer::invertsMask`).
    bool invertsMask = false;
    /// The node is its parent's mask: drawn into the parent's mask surface, not among its sublayers
    /// (`CompositionNode::mask`).
    bool isMask = false;

    /// The node can draw pixels supplied by another layer or outside its own changed region.
    bool hasIndirectBackdropInput() const {
        return hasFilters || hasMask || replaysSource || drawsOutput || drawsField || capturesBackdrop ||
               meshed || hasImageShadow;
    }

    bool operator==(const SceneNode &) const = default;
};

/// Filter declarations precede output-handle references. SceneSnapshot retains filter identity;
/// each record expresses one source-to-consumer dependency.
struct SourceBinding {
    NodeID source = noNode;
    NodeID consumer = noNode;

    bool operator==(const SourceBinding &) const = default;
};

enum class BindingStatus : uint8_t {
    Accepted,
    MissingSource,
};

enum class RenderRoute : uint8_t {
    Direct,
    Offscreen,
    Field,
    Backdrop,
};

struct CompositionNode {
    /// Conservative production demand. A dead subtree has no external readers.
    bool live = true;
    bool culledSubtreeRoot = false;
    std::vector<NodeID> children;
    /// Whether a filter or output handle reads this instance, independently of display.
    bool hasConsumers = false;
    bool containsBackdrop = false;
    bool groupsOpacity = false;
    bool projected = false;
    /// The node's rectilinear transform is drawn through its subtree's context mapping: the subtree
    /// draws directly into the enclosing target, scaled, without a projection pass, and a surface in
    /// it is rasterized in its layer's space and composited stretched; a backdrop in it, and a group
    /// holding one, keep the target's pixel grid, so a backdrop captures and filters the target
    /// texel for texel. Only a subtree without a transformed or
    /// nested backdrop, a backdrop filter that cannot carry the scale, a field holding a backdrop, a
    /// direct shadow, a binding across transforms or an output of a source not rasterized in its
    /// layer's space, trilinearly minified content or antialiased edges is mapped; any other
    /// transformed node is `projected`.
    bool mapped = false;
    /// Color groups requiring the already-composited target below them at execution time.
    bool deferredComposite = false;
    /// Portal projection waits for destination backdrop pixels before rasterizing its replay.
    bool deferredProjection = false;
    /// The node is drawn through its mesh (`SceneNode::meshed`): it is `projected` (its subtree drawn in its
    /// own space, whatever its transform) and rasters offscreen, and the mesh draw takes the projection's
    /// place, its transform concatenated into the mesh's.
    bool meshed = false;
    /// The node's mask (`SceneNode::isMask`), drawn into the node's mask surface before the node; `noNode`
    /// without one. It is not among `children`, so it takes no part in the node's entry count, its
    /// sublayer contents or its routing summaries.
    NodeID mask = noNode;
    /// Conservative entry count before source routing, saturated at two.
    uint8_t drawnEntries = 0;
    RenderRoute route = RenderRoute::Direct;

    bool operator==(const CompositionNode &) const = default;

    bool rastersOffscreen() const {
        return route != RenderRoute::Direct;
    }
};

/// Platform-independent scene routing composition, consumed by preparation and backend execution.
/// This is not a GPU pass graph: texture regions, filter internals and capture-prefix resource
/// dependencies remain in the executor until the next extraction step.
struct SceneComposition {
    bool valid = false;
    std::vector<CompositionNode> nodes;
    std::vector<BindingStatus> bindings;
    /// Children before parents, preserving sibling painter order. Backdrop barriers remain
    /// in their enclosing color list until that list is actually composited.
    std::vector<NodeID> executionOrder;
};

SceneComposition buildSceneComposition(
    const std::vector<SceneNode> &nodes,
    const std::vector<SourceBinding> &bindings,
    const std::vector<bool> &culled = {}
);

/// The first condition, in routing precedence, that sends the node to its own pass: backdrop,
/// field, filter, output consumer, group opacity, isolation, clip, mask, mesh, then projection. A
/// direct, untransformed node has no reason of its own.
RenderPassReason offscreenReason(const SceneNode &node, const CompositionNode &composition);

bool meshReadsDestination(const SceneNode &node);

} // namespace ipr::rendering
