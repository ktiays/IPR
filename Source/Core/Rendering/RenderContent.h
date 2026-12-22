//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/CornerMask/MaskCorners.h"
#include "Rendering/FilterChain.h"
#include "Rendering/FilterNode.h"
#include "Rendering/LayerMask.h"
#include "Rendering/MeshDraw.h"
#include "Rendering/Projection.h"
#include "Rendering/RenderContentGeometry.h"
#include "Rendering/RenderContext.h"
#include "Rendering/SurfaceRegistry.h"
#include "Scene/LayerOutput.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ipr::rendering {

struct DeferredGroup;

struct ShadowDraw;
struct GradientDraw;
struct SDFEffectDraw;
struct SDFEffectDraws;

/// One entry of a draw list: a rendered region (`RenderContentGeometry`) with the surface that holds
/// it and how it is composited, or a barrier carrying a group drawn when the list reaches it.
/// Copying keeps the surface while giving the copy its own frame, texture rects, opacity, encoding
/// and state.
struct RenderContent : RenderContentGeometry {
    /// The surface holding the region; policy reads its description, a backend resolves it.
    SurfaceRef surface;
    /// How the surface is sampled where it is drawn smaller or larger than its texels: the layer's
    /// filters for its own content, linear otherwise. A mipmapped texture is read at its level 0
    /// unless the minification filter is trilinear.
    ContentFilter minificationFilter = ContentFilter::Linear;
    ContentFilter magnificationFilter = ContentFilter::Linear;
    /// Distances in points from the frame's left, top, right and bottom edges inward to the
    /// content edges the layer antialiases (allowsEdgeAntialiasing); negative for an edge drawn
    /// without it. The frame then covers the pixels those edges touch.
    std::array<float, 4> edgeCoverage{-1.0f, -1.0f, -1.0f, -1.0f};
    bool compositesInParent = true;
    /// The surface whose texels this entry samples are all opaque: a whole-image rasterization in
    /// the atlas or a dedicated texture that its rasterizer checked. It vouches only while `surface`
    /// is still this surface (a copy that replaces the surface, such as a filter's output, loses it)
    /// and the entry samples color. Solid fills state their alpha in `solidColor` instead.
    SurfaceID opaqueSurface;
    /// Whether `opaqueSurface` vouches for `surface`.
    bool samplesOpaqueSurface() const { return surface && opaqueSurface.isValid() && opaqueSurface == surface->id(); }
    /// The surface is a transient pool texture produced for this frame; the pass that consumes it
    /// (a composite, a projection) returns it to the pool once encoded, unless the frame still reads
    /// it as a filter source. Never set on a wrapper of another target, an atlas, a persistent
    /// raster or an output.
    bool pooled = false;
    std::shared_ptr<LayerOutput> referencedOutput;
    /// A filter chain's last node, a color matrix that needs no surface: not drawn into the chain's result but where the result is composited, with the
    /// layer's color (`entryCompositing` turns it into the entry's `colorMatrixDraw`).
    std::optional<FilterChainNode> destinationColorMatrix;
    /// The color-matrix draw this entry's composite runs: the sample through the operation, times the entry's draw color.
    std::shared_ptr<const ColorMatrixDraw> colorMatrixDraw;
    /// The SDF effect this entry draws in its destination (`SDFEffectDraw`); copies of the entry share it.
    std::shared_ptr<const SDFEffectDraw> sdfEffectDraw;
    /// The layer shadow part this entry draws (`Rendering/Shadow/ShadowDraw.h`); parts of one draw
    /// share it.
    std::shared_ptr<const ShadowDraw> shadowDraw;
    /// The gradient layer fill this entry draws (`Rendering/GradientDraw.h`): its surface is the colour
    /// map, its texture rect the layer's bounds in unit coordinates.
    std::shared_ptr<const GradientDraw> gradientDraw;
    /// The layer's mask this entry's composite multiplies by (`LayerMaskDraw`); null without one.
    std::shared_ptr<const LayerMaskDraw> maskDraw;
    /// The group a barrier entry draws; shared across copies of the entry.
    std::shared_ptr<DeferredGroup> deferredGroup;
    /// For an entry whose compositing mode needs a transparent source (`needsTransparentSource`:
    /// destination-in or multiply), the enclosing context clip in draw-list points (none when
    /// unbounded). `FrameBuilder::drawList` clears the remainder of this clip outside the entry's
    /// bounds under the same blend mode.
    std::optional<Rect> transparentSourceClip;
};

struct SDFEffectDraw {
    std::shared_ptr<const SDFEffectContent> effect;
    std::shared_ptr<const RenderContent> field;
    /// The effect's draws reading the field (`sdfEffectDraws`), which the composite runs with its own
    /// pipelines; `SDFEffectDraws::blends` does not apply there.
    std::shared_ptr<const SDFEffectDraws> draws;
    /// The backend's prepared draws. Core never reads it.
    mutable std::shared_ptr<void> encoded;
};

struct DeferredGroup {
    std::weak_ptr<Layer> layer;
    bool capturesBackdrop = false;
    bool masksCorners = false;
    /// The container's clip, centered in the list's points.
    RoundedClip cornerClip;
    /// The corners' restore quads in the list's points, where the children's own rounded clip covers
    /// everything (IPR's own in-place admission only; a corner-mask bracket clips the children to its
    /// rectangular raster bounds).
    std::vector<Rect> cornerRegions;
    /// The container's `MaskCorners::begin` inputs, with their transform to the list's points.
    std::optional<MaskCornersInput> cornerMask;
    /// Bitmask of corners (TL, TR, BL, BR) that the corner mask restores.
    uint8_t maskedCorners = 0;
    /// The rounded clips of the entry a backdrop stage composites in place, centered in its list's
    /// points; set by the list that draws it.
    std::vector<RoundedClip> compositeClips;
    /// The children with the container's rounded clip on each entry, drawn instead where the
    /// destination cannot be copied.
    std::vector<std::shared_ptr<RenderContent>> roundedChildren;
    /// Maps replay-local points to points relative to `rasterRect`'s origin.
    std::optional<ProjectionMatrix> projection;
    std::vector<std::shared_ptr<RenderContent>> children;
    /// The context the group's children were laid out in; the backend draws them with its
    /// execution state for this context.
    ipr::RenderContext context;
    /// The layer's coordinates to its list's points (the layer's context mapping): with the list's capture
    /// offset and the render scale, the capture's buffer transform.
    ContextMapping layerMapping;
    /// A lone backdrop drawn through its mesh (`SceneNode::drawsBackdropMesh`): its layer's points to its
    /// list's points, its own transform included, which `layerMapping` leaves out. The capture's buffer
    /// transform and the mesh draw take it in `layerMapping`'s place (`FrameBuilder::drawBackdropMesh`).
    /// On a deferred projection group (`projection` set), the group is a meshed backdrop's
    /// (`meshReadsDestination`): its children are drawn over the capture mapped through `projection` and
    /// then through the mesh with this matrix (`FrameBuilder::renderMeshedLayer`).
    std::optional<MeshMatrix> meshToList;
    /// The layer's prepared filter chain (`rendering::prepareFilters`).
    FilterChain chain;
    /// The group's raster, in the list's points. A projected group's may be empty.
    Rect rasterRect{0, 0, 0, 0};
    /// The output clip, in the list's points: unbounded, empty or a rectangle.
    ProjectionBounds clipRect{ProjectionBoundsKind::Finite, Rect{0, 0, 0, 0}};
    double opacity = 0;
    /// The group's draw color's red, green and blue over `opacity` (`RenderContentGeometry::tint`).
    std::array<float, 3> tint{1, 1, 1};
    /// The points the capture extends beyond `rasterRect`: the larger of `marginWidth` and the
    /// chain's input margin.
    double margin = 0;
    /// `BackdropLayer::marginWidth`, in points.
    double marginWidth = 0;
    /// The rect, in `rasterRect`'s space, a glass backdrop captures, or empty for the raster rect
    /// dilated by `margin`: its bounds outset by its margin; reads beyond it take the capture's edge.
    ProjectionBounds captureLimit{ProjectionBoundsKind::Empty, {}};
    Size sourceSurfaceSize{};
    /// The filtered raster before compositing, set when the group has executed: what output and
    /// filter consumers read.
    std::shared_ptr<RenderContent> result;
    /// The layer's image shadow drawn from `result` when the group executes: composited before the
    /// group entry, or after it when `shadowAfter` (inverted shadow, `appendImageShadowEntries`).
    std::shared_ptr<RenderContent> shadow;
    bool shadowAfter = false;
    /// The layer has a mask (`SceneNode::hasMask`): `maskContents`, laid out in the mask's context over the
    /// group's raster (`FrameBuilder::maskContextForLayer`), are drawn into the mask surface the group's entry
    /// is composited with (`FrameBuilder::drawLayerMask`).
    bool masked = false;
    std::vector<std::shared_ptr<RenderContent>> maskContents;
    /// Set by a projection or a mesh that draws this group in its layer's space before the layer's transform
    /// (`FrameBuilder::splitLayerMask`): the group's entry is drawn unmasked and its mask's entry, placed as the
    /// entry is in the list's points (null for a mask that draws nothing there), is left in the slot, so that
    /// the mask combines after the transform and the mesh. Copies of the group
    /// (`offsetEntry`) share the slot.
    struct DeferredMask {
        std::shared_ptr<RenderContent> mask;
    };
    std::shared_ptr<DeferredMask> deferredMask;

    /// The children draw in the list's space and target, in place: a corner mask.
    bool drawsChildrenInPlace() const { return masksCorners; }

    /// `margin`, in the layer's points, in the target's points: a group under an axis-aligned scale
    /// keeps the target's pixel grid while its margins stay in its
    /// layer's points. Both axes take the larger scale: a filter may exchange a vector's components
    /// after the scale (GlassForegroundFilter's dispersion), so a reach along one axis of the layer
    /// can land along the other.
    double targetMargin() const { return margin * std::max(context.mapping.scaleX, context.mapping.scaleY); }
};

/// A rectangle of whole pixels by its edges, the maximum edges exclusive.
struct PixelEdges {
    int32_t minX = 0;
    int32_t minY = 0;
    int32_t maxX = 0;
    int32_t maxY = 0;
};

/// Where a barrier reached in a draw list captures from: a presented target and the translation
/// from the list's point space to that target's point space.
struct CaptureTarget {
    SurfaceRef surface;
    /// The target's valid pixel extent (the pool may hand out a larger texture).
    Size pixelSize{};
    Point offset{};
    /// A backdrop group's capture surface: `surface` holds the
    /// destination's pixels of `surfaceRect` (in the destination's pixels) from its own origin.
    /// `pixelSize` and `offset` stay the destination's, so regions, clips and draws are computed in
    /// the destination's pixels exactly as they would be there, and the surface's origin, an
    /// integer, is subtracted only where the surface is addressed.
    bool groupSurface = false;
    PixelEdges surfaceRect;
    /// The backend object of the destination whose pixels `surface` holds, when it is a view of
    /// another target's pixels (a backdrop group's capture surface or an accumulator); null when
    /// `surface` is the destination itself. Backdrop groups share one capture per destination.
    const void *destinationObject = nullptr;
    /// The source is the root frame target, addressed in frame pixels.
    bool isFrameTarget = false;

    /// The identity of the pixel space this capture reads: the destination's backend object.
    const void *destination() const {
        return destinationObject ? destinationObject : (surface ? surface->backendObject() : nullptr);
    }

    /// The surface texel holding the destination pixel at the origin (zero outside a group surface).
    Point texelOrigin() const {
        return groupSurface ? Point{(double)surfaceRect.minX, (double)surfaceRect.minY} : Point{0, 0};
    }
};

} // namespace ipr::rendering
