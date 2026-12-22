//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/SceneComposition.h"
#include "Rendering/RenderDependencies.h"
#include <algorithm>

namespace ipr::rendering {
namespace {

/// Offscreen surface for a rounded clip over more than one entry, where neither a corner-mask bracket
/// nor IPR's in-place corner mask draws it.
bool surfacesRoundedClip(const SceneNode &node) {
    return node.clipsRoundedBounds && !node.bracketsRoundedClip && !node.masksCornersInPlace &&
           !node.drawsOwnRoundedShapes;
}

bool needsBlendSurface(const SceneNode &node, uint8_t entries, bool hasChildren) {
    if (!node.blendsSubtree) {
        return false;
    }
    // A single direct leaf (gradient or content without sublayers, shadow, or rounded clip)
    // composites directly into its parent with the layer's blend mode without an offscreen pass.
    if (!hasChildren && entries == 1 && (node.hasGradient || node.hasContent) && !node.hasShadow &&
        !node.clipsRoundedBounds && !node.drawsOutput && !node.replaysSource) {
        return false;
    }
    return true;
}

bool intrinsicRaster(const SceneNode &node, uint8_t entries, bool hasChildren) {
    return node.hasFilters || node.hasRasterizer || node.capturesBackdrop ||
           needsBlendSurface(node, entries, hasChildren) || node.isolatesCompositing || node.groupsBlending ||
           node.meshed || node.hasMask || ((node.translucent || surfacesRoundedClip(node)) && entries > 1);
}

} // namespace

bool meshReadsDestination(const SceneNode &node) {
    return node.meshed && node.capturesBackdrop;
}

SceneComposition buildSceneComposition(
    const std::vector<SceneNode> &nodes,
    const std::vector<SourceBinding> &bindings,
    const std::vector<bool> &culled
) {
    SceneComposition composition;
    composition.nodes.resize(nodes.size());
    composition.bindings.resize(bindings.size(), BindingStatus::MissingSource);
    if (nodes.empty()) {
        composition.valid = bindings.empty();
        return composition;
    }
    if (nodes[0].parent != noNode) {
        return composition;
    }
    for (NodeID i = 1; i < nodes.size(); ++i) {
        if (nodes[i].parent >= i) {
            return composition;
        }
        // A mask is drawn into its layer's mask surface, not among its sublayers.
        if (nodes[i].isMask && nodes[nodes[i].parent].hasMask && composition.nodes[nodes[i].parent].mask == noNode) {
            composition.nodes[nodes[i].parent].mask = i;
            continue;
        }
        composition.nodes[nodes[i].parent].children.push_back(i);
    }

    for (NodeID node = 0; node < nodes.size(); ++node) {
        auto &entry = composition.nodes[node];
        entry.live = node >= culled.size() || !culled[node];
        entry.culledSubtreeRoot =
            !entry.live && (nodes[node].parent == noNode || composition.nodes[nodes[node].parent].live);
    }

    // Reverse pre-order computes summaries without recursion, including children that will later
    // be consumed as filter sources. Preserve the existing conservative opacity grouping rule.
    for (NodeID i = nodes.size(); i-- > 0;) {
        const auto &input = nodes[i];
        auto &output = composition.nodes[i];
        if (!output.live) {
            continue;
        }
        unsigned entries = unsigned(input.hasContent) + unsigned(input.hasShadow) + unsigned(input.hasGradient);
        output.containsBackdrop = input.capturesBackdrop;
        for (NodeID child : output.children) {
            const auto &childComposition = composition.nodes[child];
            if (!childComposition.live) {
                continue;
            }
            entries = std::min(
                2u,
                entries + (intrinsicRaster(nodes[child], childComposition.drawnEntries, !childComposition.children.empty())
                               ? 1u
                               : childComposition.drawnEntries)
            );
            output.containsBackdrop |= childComposition.containsBackdrop;
        }
        output.drawnEntries = static_cast<uint8_t>(entries);
    }

    for (size_t i = 0; i < bindings.size(); ++i) {
        const auto &binding = bindings[i];
        if (binding.source >= nodes.size() || binding.consumer >= nodes.size()) {
            continue;
        }
        auto &source = composition.nodes[binding.source];
        source.hasConsumers |= source.live && composition.nodes[binding.consumer].live;
        composition.bindings[i] = BindingStatus::Accepted;
    }

    for (NodeID i = 0; i < nodes.size(); ++i) {
        const auto &input = nodes[i];
        auto &output = composition.nodes[i];
        if (!output.live) {
            continue;
        }
        output.groupsOpacity = input.translucent && output.drawnEntries > 1;
        if (input.capturesBackdrop) {
            output.route = RenderRoute::Backdrop;
        } else if (input.hasRasterizer) {
            output.route = RenderRoute::Field;
        } else if (input.hasFilters || input.hasImageShadow || output.hasConsumers || output.groupsOpacity ||
                   needsBlendSurface(input, output.drawnEntries, !output.children.empty()) ||
                   input.isolatesCompositing || input.groupsBlending ||
                   (surfacesRoundedClip(input) && output.drawnEntries > 1) || input.meshed || input.hasMask) {
            output.route = RenderRoute::Offscreen;
        }
    }

    // Whether each subtree draws under a context mapping with a scale: no node in it needs a
    // projection or draws what is not yet evaluated under a scale. A backdrop captures the
    // destination its mapped ancestors draw into, or a group's raster, on the target's pixel grid
    // (`LayerRenderer::rastersInLayerSpace`), filters it there (`Filter::carriesAxisScale`) and
    // holds no other backdrop in its own. A filter
    // places a source drawn under the same transformed ancestor by a translation in that
    // ancestor's space, so such a binding may lie under the mapping; a binding across transforms
    // keeps both ends out of it. A layer output is stored in its source's raster at the source's
    // size in points, so its source must be rasterized in its layer's space: a backdrop, a field or
    // a surface without a backdrop inside. A field is data for its consumers, never drawn.
    std::vector<NodeID> transformRoot(nodes.size(), noNode);
    for (NodeID i = 0; i < nodes.size(); ++i) {
        transformRoot[i] = nodes[i].transformClass != TransformClass::Identity ? i
                           : nodes[i].parent == noNode                         ? noNode
                                                       : transformRoot[nodes[i].parent];
    }
    std::vector<bool> bindingBlocked(nodes.size(), false);
    for (const auto &binding : bindings) {
        if (binding.source >= nodes.size() || binding.consumer >= nodes.size()) {
            continue;
        }
        const auto &source = composition.nodes[binding.source];
        const bool sourceInLayerSpace = source.route == RenderRoute::Backdrop ||
                                        source.route == RenderRoute::Field ||
                                        (source.route == RenderRoute::Offscreen && !source.containsBackdrop);
        if (transformRoot[binding.source] != transformRoot[binding.consumer] ||
            (nodes[binding.consumer].drawsOutput && !sourceInLayerSpace)) {
            bindingBlocked[binding.source] = true;
            bindingBlocked[binding.consumer] = true;
        }
    }
    std::vector<NodeID> unitScaleNodes;
    std::vector<bool> canRestoreUnitScale(nodes.size(), false);
    std::vector<bool> inScaledChain(nodes.size(), false);
    std::vector<bool> childMappingReset(nodes.size(), false);
    for (NodeID i = 0; i < nodes.size(); ++i) {
        const auto &input = nodes[i];
        const auto &output = composition.nodes[i];
        if (!output.live) {
            continue;
        }
        const NodeID p = input.parent;
        bool scaled = p != noNode ? inScaledChain[p] : false;
        bool reset = p != noNode ? childMappingReset[p] : false;
        if (input.meshed || (input.transformClass == TransformClass::Projected && !input.drawsBackdropMesh)) {
            scaled = false;
            reset = false;
        } else if (input.restoresUnitScale && !input.drawsBackdropMesh &&
                   input.transformClass == TransformClass::Rectilinear && scaled && !reset) {
            canRestoreUnitScale[i] = true;
            unitScaleNodes.push_back(i);
            scaled = false;
            reset = false;
        } else if (input.transformClass == TransformClass::Rectilinear && !input.drawsBackdropMesh) {
            scaled = true;
        }
        inScaledChain[i] = scaled;
        childMappingReset[i] =
            reset || (scaled && output.rastersOffscreen() && output.route != RenderRoute::Backdrop &&
                      !output.containsBackdrop);
    }
    if (!unitScaleNodes.empty()) {
        std::vector<NodeID> subtreeEnd(nodes.size(), 0);
        for (NodeID i = nodes.size(); i-- > 0;) {
            NodeID end = i + 1;
            const auto &output = composition.nodes[i];
            for (const NodeID child : output.children) {
                end = std::max(end, subtreeEnd[child]);
            }
            if (output.mask != noNode) {
                end = std::max(end, subtreeEnd[output.mask]);
            }
            subtreeEnd[i] = end;
        }
        for (const auto &binding : bindings) {
            if (binding.source >= nodes.size() || binding.consumer >= nodes.size()) {
                continue;
            }
            for (const NodeID unitNode : unitScaleNodes) {
                const bool sourceInside = binding.source >= unitNode && binding.source < subtreeEnd[unitNode];
                const bool consumerInside = binding.consumer >= unitNode && binding.consumer < subtreeEnd[unitNode];
                if (sourceInside != consumerInside) {
                    canRestoreUnitScale[unitNode] = false;
                }
            }
        }
    }
    std::vector<bool> drawsUnderScale(nodes.size(), false);
    std::vector<bool> drawsUnderMapping(nodes.size(), false);
    for (NodeID i = nodes.size(); i-- > 0;) {
        const auto &input = nodes[i];
        const auto &output = composition.nodes[i];
        if (!output.live) {
            continue;
        }
        const bool backdrop = output.route == RenderRoute::Backdrop;
        bool capturesInside = false;
        for (NodeID child : output.children) {
            capturesInside = capturesInside ||
                             (composition.nodes[child].live && composition.nodes[child].containsBackdrop);
        }
        // A backdrop, and a group holding one, keep the target's pixel grid under the mapping, so
        // their filters must be exact on it; one whose filters cannot carry the scale keeps its
        // ancestors projected.
        const bool keepsTargetGrid =
            backdrop || (output.route == RenderRoute::Offscreen && output.containsBackdrop);
        const bool filtersCarry = !keepsTargetGrid || input.filtersCarryAxisScale;
        // A lone backdrop's mesh draw carries its transform, so the backdrop itself captures and draws in
        // its context's space, as an untransformed one does.
        const bool projectsItself = input.transformClass == TransformClass::Projected && !input.drawsBackdropMesh;
        const bool capturesDestination = !backdrop || (!projectsItself && !capturesInside);
        const bool draws = capturesDestination && filtersCarry &&
                           !(output.route == RenderRoute::Field && output.containsBackdrop) && !bindingBlocked[i] &&
                           !projectsItself && !input.minifiesTrilinearly && !input.antialiasesEdges && !input.meshed;
        bool scaled = draws;
        for (NodeID child : output.children) {
            scaled = scaled && (!composition.nodes[child].live || drawsUnderScale[child]);
        }
        drawsUnderScale[i] = scaled;
        if (canRestoreUnitScale[i]) {
            drawsUnderMapping[i] = true;
        } else {
            bool mapped = draws;
            for (NodeID child : output.children) {
                mapped = mapped && (!composition.nodes[child].live || drawsUnderMapping[child]);
            }
            drawsUnderMapping[i] = mapped;
        }
    }

    std::vector<bool> childHasActiveMappedScale(nodes.size(), false);
    for (NodeID i = 0; i < nodes.size(); ++i) {
        const auto &input = nodes[i];
        auto &output = composition.nodes[i];
        if (!output.live) {
            continue;
        }
        output.meshed = input.meshed;
        const bool incomingScaled = input.parent != noNode ? childHasActiveMappedScale[input.parent] : false;
        if (canRestoreUnitScale[i] && incomingScaled) {
            output.mapped = true;
            output.projected = false;
            childHasActiveMappedScale[i] = false;
        } else {
            const bool draws = canRestoreUnitScale[i] ? drawsUnderScale[i] : drawsUnderMapping[i];
            output.mapped =
                !input.meshed && !input.drawsBackdropMesh && input.transformClass == TransformClass::Rectilinear &&
                draws;
            output.projected =
                (input.transformClass != TransformClass::Identity && !output.mapped && !input.drawsBackdropMesh) ||
                input.meshed;
            bool nextScaled = incomingScaled;
            if (output.projected || output.meshed) {
                nextScaled = false;
            } else if (output.mapped) {
                nextScaled = true;
            }
            if (nextScaled && output.rastersOffscreen() && output.route != RenderRoute::Backdrop &&
                !output.containsBackdrop) {
                nextScaled = false;
            }
            childHasActiveMappedScale[i] = nextScaled;
        }
        // Transformed containers capture beneath their children at composition time. A meshed group holding
        // a backdrop is drawn whole before its mesh, its backdrops reading the group's surface, unless the
        // group's own layer is the backdrop (`meshReadsDestination`).
        output.deferredProjection = output.projected && !input.hasRasterizer && output.containsBackdrop &&
                                    !input.isolatesCompositing && (!input.meshed || meshReadsDestination(input));
        output.deferredComposite =
            output.route == RenderRoute::Backdrop ||
            (output.route == RenderRoute::Offscreen && output.containsBackdrop &&
             (!output.projected || output.deferredProjection) && !input.isolatesCompositing);
    }
    RenderDependencies dependencies;
    dependencies.inputs.reserve(nodes.size());
    for (const auto &node : composition.nodes) {
        dependencies.inputs.push_back(node.children);
        // The mask's entries are drawn when its layer is.
        if (node.mask != noNode) {
            dependencies.inputs.back().push_back(node.mask);
        }
    }
    auto ordered = orderRenderDependencies(dependencies);
    composition.executionOrder = std::move(ordered.executionOrder);
    std::erase_if(composition.executionOrder, [&](NodeID node) { return !composition.nodes[node].live; });
    composition.valid = true;
    return composition;
}

RenderPassReason offscreenReason(const SceneNode &node, const CompositionNode &composition) {
    if (composition.route == RenderRoute::Backdrop) {
        return RenderPassReason::backdrop;
    }
    if (composition.route == RenderRoute::Field) {
        return RenderPassReason::field;
    }
    if (composition.route == RenderRoute::Offscreen) {
        if (node.hasFilters) {
            return RenderPassReason::filter;
        }
        if (node.hasImageShadow) {
            return RenderPassReason::shadow;
        }
        if (composition.hasConsumers) {
            return RenderPassReason::outputConsumer;
        }
        if (composition.groupsOpacity) {
            return RenderPassReason::groupOpacity;
        }
        if (node.blendsSubtree || node.isolatesCompositing || node.groupsBlending) {
            return RenderPassReason::isolation;
        }
        if (surfacesRoundedClip(node)) {
            return RenderPassReason::clip;
        }
        if (node.hasMask) {
            return RenderPassReason::mask;
        }
    }
    if (composition.meshed) {
        return RenderPassReason::mesh;
    }
    if (composition.projected) {
        return RenderPassReason::projection;
    }
    return RenderPassReason::unattributed;
}

} // namespace ipr::rendering
