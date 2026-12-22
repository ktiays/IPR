//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Rendering/ContextMapping.h"
#include "Rendering/Projection.h"
#include <optional>

namespace ipr {
class SDFLayer;
}

namespace ipr::rendering {

/// The largest `inputMargin` among a layer's filters, in points (0 without one or when not finite).
double chainInputMargin(const Layer &layer);
/// How far from an output point the layer's filter chain can read its input, in points: for each
/// filter its input margin plus how far its output bounds grow a rect (a shadow's offset and
/// blur), summed along the chain, as each filter reads what the one before it wrote.
double chainReach(const Layer &layer);

/// How far beyond a requested output region the layer's prepared filter chain reads its input, in
/// points: each node's `FilterNode::propagateRoi` growth, summed (`pixel` is a target pixel in points).
double chainRegionOfInterestOutset(const Layer &layer, double pixel);

/// Whether the layer's bounds belong to what it draws (true for backdrop-capturing layers; otherwise
/// only its contents and sublayers contribute, and SDF layer bounds never do).
bool layerDrawsOverBounds(const Layer &layer);

/// Render-layer shadow values.
/// Color is premultiplied in the engine's working color space; this does not
/// introduce an additional color-space conversion.
uint8_t layerShadowOpacityByte(const Layer &layer);

Color layerShadowColor(const Layer &layer);

bool layerHasExplicitShadow(const Layer &layer);

ProjectionBounds layerShadowBounds(const Layer &layer);

bool layerHasImageShadow(const Layer &layer);

/// Maps an image shadow bounds rectangle in layer space: grows `rect` by 3.0 * `shadowRadius` and
/// shifts it by (or against) the shadow offset.
Rect imageShadowMappedBounds(const Rect &rect, const Layer &layer, bool forward);

/// Whether `LayerGeometry::applyFiltersAndClip` may bound the layer's output by other layers: a
/// glass or shadow filter's field shape or a highlight's portal source, with their
/// elements and placement. Such a layer's extent can change without a change to the layer or to
/// its sublayers' extents.
bool outputRegionReadsOtherLayers(const Layer &layer);

// Isolated clipping uses only layer bounds; the overload with a clip intersects the enclosing clip.
std::optional<Rect> layerClipBounds(const Layer &layer, const ContextMapping &mapping);
std::optional<Rect>
layerClipBounds(const Layer &layer, const ContextMapping &mapping, std::optional<Rect> clip);

// Accumulates local bounds in the same order as content preparation and child traversal.
// A rectangle without area contributes nothing, wherever it lies, as Empty does.
class LayerGeometry {
    public:
    LayerGeometry(ProjectionBounds bounds, ProjectionBounds contentBounds);
    /// The geometry of `layer`: its bounds clip it, and count towards its box only where it
    /// draws over them (`layerDrawsOverBounds`).
    LayerGeometry(const Layer &layer, ProjectionBounds contentBounds);
    LayerGeometry(Rect bounds, ProjectionBounds contentBounds);
    void includeSublayer(const Layer &layer, ProjectionBounds bounds);
    /// A sublayer instance placed by the given geometry (`SceneSnapshot::geometryTransform` and the
    /// node accessors beside it), as the overload above places a layer by its own.
    void includeSublayer(
        const Transform3D &geometryTransform,
        Point anchor,
        Point position,
        Point layoutOrigin,
        ProjectionBounds bounds
    );
    /// A sublayer's extent already in this layer's space (a meshed sublayer's frame, `meshedLayerFrame`).
    void includeSublayerFrame(ProjectionBounds frame);
    // Returns whether backdrop filter output extends beyond the available input margin.
    // scopeRoot bounds model-to-instance mapping for shared optical sources.
    bool applyFiltersAndClip(const Layer &layer, double renderScale = 1, const Layer *scopeRoot = nullptr);
    ProjectionBounds boundingBox() const;
    /// The box the layer's own surface needs when its bounding box holds more than the surface draws: with an
    /// image shadow, the domain before the shadow joins it.
    std::optional<Rect> rasterBox() const { return rasterBox_; }
    /// The domain the layer's filter chain reads, in the layer's space: the bounding box before the
    /// chain grows it, within the bounds when the layer clips. None without
    /// filters.
    std::optional<Rect> filterInputBox() const { return filterInputBox_; }

    private:
    Rect bounds_;
    Rect boundingBox_;
    std::optional<Rect> rasterBox_;
    std::optional<Rect> filterInputBox_;
};

} // namespace ipr::rendering
