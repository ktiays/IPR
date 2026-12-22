//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/LayerGeometry.h"
#include "Rendering/MeshDraw.h"
#include "Rendering/FilterNode.h"
#include "Scene/BackdropLayer.h"
#include "Scene/Filter.h"
#include "Scene/GradientLayer.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Rendering/SDFField.h"
#include "Rendering/Shadow/PathShadow.h"
#include "Scene/SDFLayer.h"
#include "Scene/PortalLayer.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace ipr::rendering {
uint8_t layerShadowOpacityByte(const Layer &layer) {
    const float opacity = std::clamp(layer.shadowOpacity(), 0.0f, 1.0f);
    const float packed = opacity * 255.0f + 0.5f;
    return packed >= 1.0f ? static_cast<uint8_t>(packed) : 0;
}

Color layerShadowColor(const Layer &layer) {
    // A null model color falls back to opaque black.
    const auto color = layer.shadowColor().value_or(Color{0, 0, 0, 1});
    if (!(color.alpha > 0)) {
        return {0, 0, 0, 0};
    }
    const Color premultiplied{
        color.red * color.alpha, color.green * color.alpha, color.blue * color.alpha, color.alpha
    };
    constexpr float kBlackSnapThreshold = 1.0f / 1024.0f;
    if (std::abs(premultiplied.red) < kBlackSnapThreshold && std::abs(premultiplied.green) < kBlackSnapThreshold &&
        std::abs(premultiplied.blue) < kBlackSnapThreshold &&
        std::abs(premultiplied.alpha - 1.0f) < kBlackSnapThreshold) {
        return {0, 0, 0, 1};
    }
    return premultiplied;
}

bool layerHasExplicitShadow(const Layer &layer) {
    if (layerShadowOpacityByte(layer) == 0 || (!layer.shadowPathIsBounds() && !layer.shadowPath())) {
        return false;
    }
    const auto color = layerShadowColor(layer);
    return color.red != 0 || color.green != 0 || color.blue != 0 || color.alpha != 0;
}

bool layerHasImageShadow(const Layer &layer) {
    if (layerShadowOpacityByte(layer) == 0 || layer.shadowPathIsBounds() || layer.shadowPath()) {
        return false;
    }
    const auto color = layerShadowColor(layer);
    return color.red != 0 || color.green != 0 || color.blue != 0 || color.alpha != 0;
}

Rect imageShadowMappedBounds(const Rect &rect, const Layer &layer, bool forward) {
    // Grow by 3.0 * radius, then shift by shadowOffset (forward for output, backward for input ROI).
    Rect result = {std::min(rect.origin.x, rect.origin.x + rect.size.width), std::min(rect.origin.y, rect.origin.y + rect.size.height),
        std::fabs(rect.size.width), std::fabs(rect.size.height)};
    const double outset = layer.shadowRadius() * 3.0;
    result.origin.x -= outset;
    result.origin.y -= outset;
    result.size.width += 2 * outset;
    result.size.height += 2 * outset;
    const double sign = forward ? 1.0 : -1.0;
    result.origin.x += layer.shadowOffset().x * sign;
    result.origin.y += layer.shadowOffset().y * sign;
    return result;
}

ProjectionBounds layerShadowBounds(const Layer &layer) {
    if (!layerHasExplicitShadow(layer)) {
        return {};
    }
    // The inverted path's DoD is infinite, not its path hull or the layer bounds.
    // The caller applies the layer/ancestor clipping after this contribution.
    if (layer.invertsShadow()) {
        return {ProjectionBoundsKind::Unbounded, {}};
    }
    std::optional<Rect> bounds = layer.shadowPathIsBounds() ? std::optional<Rect>{layer.bounds()}
                                                            : shadowPathBounds(Path{*layer.shadowPath()});
    if (!bounds || bounds->size.width <= 0 || bounds->size.height <= 0) {
        return {};
    }
    const double margin = 3.0 * static_cast<float>(layer.shadowRadius());
    const auto offset = layer.shadowOffset();
    bounds->origin.x += static_cast<float>(offset.x) - margin;
    bounds->origin.y += static_cast<float>(offset.y) - margin;
    bounds->size.width += 2 * margin;
    bounds->size.height += 2 * margin;
    if (bounds->size.width <= 0 || bounds->size.height <= 0) {
        return {};
    }
    return {ProjectionBoundsKind::Finite, *bounds};
}

namespace {
const Rect nullRect{INFINITY, INFINITY, 0, 0};
// Preserve the symmetric representable envelope when passing unbounded geometry
// through the existing Rect-valued filter API.
constexpr double kMaximum = std::numeric_limits<double>::max();
const Rect unboundedRect{-kMaximum / 2, -kMaximum / 2, kMaximum, kMaximum};

bool isNull(Rect rect) {
    return rect.origin.x == INFINITY || rect.origin.y == INFINITY;
}

Rect rectForBounds(ProjectionBounds bounds) {
    switch (bounds.kind) {
        case ProjectionBoundsKind::Empty:
            return nullRect;
        case ProjectionBoundsKind::Unbounded:
            return unboundedRect;
        case ProjectionBoundsKind::Finite:
            return bounds.rect;
    }
}

ProjectionBounds boundsForRect(Rect rect) {
    if (isNull(rect)) {
        return {};
    }
    if (rect == unboundedRect) {
        return {ProjectionBoundsKind::Unbounded, {}};
    }
    return {ProjectionBoundsKind::Finite, rect};
}

// Normalize before computing far edges; addition order affects pixel-boundary rounding.
Rect standardized(Rect rect) {
    return {minX(rect), minY(rect), std::fabs(rect.size.width), std::fabs(rect.size.height)};
}

// A zero-area rectangle contributes nothing to a union.
bool hasArea(Rect rect) {
    return !isNull(rect) && std::fabs(rect.size.width) > 0 && std::fabs(rect.size.height) > 0;
}

Rect united(Rect a, Rect b) {
    if (!hasArea(b)) {
        return hasArea(a) ? a : nullRect;
    }
    if (!hasArea(a)) {
        return b;
    }
    a = standardized(a);
    b = standardized(b);
    const double x = std::fmin(a.origin.x, b.origin.x);
    const double y = std::fmin(a.origin.y, b.origin.y);
    return {x, y, std::fmax(maxX(a), maxX(b)) - x, std::fmax(maxY(a), maxY(b)) - y};
}

Rect intersected(Rect a, Rect b) {
    if (isNull(a) || isNull(b)) {
        return nullRect;
    }
    a = standardized(a);
    b = standardized(b);
    const double x0 = std::fmax(minX(a), minX(b));
    const double y0 = std::fmax(minY(a), minY(b));
    const double x1 = std::fmin(maxX(a), maxX(b));
    const double y1 = std::fmin(maxY(a), maxY(b));
    if (x0 > x1 || y0 > y1) {
        return nullRect;
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

bool contains(Rect a, Rect b) {
    if (isNull(b)) {
        return true;
    }
    if (isNull(a)) {
        return false;
    }
    a = standardized(a);
    b = standardized(b);
    return minX(a) <= minX(b) && minY(a) <= minY(b) && maxX(a) >= maxX(b) && maxY(a) >= maxY(b);
}

// A conservative bound of an untransformed SDF layer's zero contour, in its points: its elements'
// placed rectangles grown by how far the union can lower a distance (a quarter of the smoothness
// per further element: k' t (1 − t) with k' ≤ smoothness) and how far a blur moves the contour out
// (radius × √(π / 2), the mean offset of the kernel for a 1-Lipschitz field).
std::optional<Rect> fieldContourBounds(const SDFLayer &shape) {
    if (!shape.filters().empty() || shape.geometryTransform() != Transform3D{} || shape.backgroundLayer()) {
        return std::nullopt;
    }
    const auto field = sdfField(shape);
    if (!field || field->elements.empty()) {
        return std::nullopt;
    }
    Rect result = nullRect;
    for (const auto &element : field->elements) {
        const Rect &r = element.rect;
        for (const Point corner :
             {Point{r.origin.x, r.origin.y},
              Point{r.origin.x + r.size.width, r.origin.y},
              Point{r.origin.x + r.size.width, r.origin.y + r.size.height},
              Point{r.origin.x, r.origin.y + r.size.height}}) {
            const Point placed = element.placement.apply(corner);
            if (isNull(result)) {
                result = {placed.x, placed.y, 0, 0};
            } else {
                const double x0 = std::fmin(minX(result), placed.x);
                const double y0 = std::fmin(minY(result), placed.y);
                const double x1 = std::fmax(maxX(result), placed.x);
                const double y1 = std::fmax(maxY(result), placed.y);
                result = {x0, y0, x1 - x0, y1 - y0};
            }
        }
    }
    const double smoothing = std::max(0.0, shape.smoothness()) / 4.0 * double(field->elements.size() - 1) +
                             std::max(0.0, shape.gaussianRadius()) * std::sqrt(std::numbers::pi * 0.5);
    if (!std::isfinite(smoothing)) {
        return std::nullopt;
    }
    result.origin.x -= smoothing;
    result.origin.y -= smoothing;
    result.size.width += 2 * smoothing;
    result.size.height += 2 * smoothing;
    return result;
}

// Resolve translations only inside the current replay scope. References outside it
// may resolve to another instance and retain the conservative output domain.
std::optional<Point> originInScope(const Layer &layer, const Layer *scopeRoot) {
    Point origin;
    const Layer *current = &layer;
    while (current != scopeRoot) {
        if (!current || current->geometryTransform() != Transform3D{}) {
            return std::nullopt;
        }
        const auto translation = current->layoutOrigin();
        origin.x += translation.x;
        origin.y += translation.y;
        current = current->superlayer();
    }
    return scopeRoot ? std::optional<Point>(origin) : std::nullopt;
}

// Bound known optical outputs without changing their source field or input reach.
std::optional<Rect> opticalOutputRegion(const Layer &layer, double scale, const Layer *scopeRoot) {
    // A background color draws over the bounds, outside every region below.
    if (layer.filters().size() != 1 || !(scale > 0) || layer.backgroundLayer()) {
        return std::nullopt;
    }
    const auto *glass = dynamic_cast<const GlassBackgroundFilter *>(layer.filters()[0].get());
    if (!glass || !layer.capturesBackdrop() || glass->visualization() != GlassVisualization::None ||
        layer.content() || layer.sublayers().size() != 1 || glass->shape() != layer.sublayers()[0]) {
        return std::nullopt;
    }
    const std::shared_ptr<SDFLayer> shape = glass->shape();
    if (!shape) {
        return std::nullopt;
    }
    Point origin = shape->layoutOrigin();
    if (shape->superlayer() != &layer) {
        const auto sourceOrigin = originInScope(*shape, scopeRoot);
        const auto consumerOrigin = originInScope(layer, scopeRoot);
        if (!sourceOrigin || !consumerOrigin) {
            return std::nullopt;
        }
        origin = {sourceOrigin->x - consumerOrigin->x, sourceOrigin->y - consumerOrigin->y};
    }
    const auto bounds = fieldContourBounds(*shape);
    if (!bounds) {
        return std::nullopt;
    }
    Rect result = glass->outputBounds(*bounds);
    const double padding = 2 / scale;
    if (!std::isfinite(result.origin.x) || !std::isfinite(result.origin.y) ||
        !std::isfinite(result.size.width) || !std::isfinite(result.size.height)) {
        return std::nullopt;
    }
    result.origin.x += origin.x - padding;
    result.origin.y += origin.y - padding;
    result.size.width += 2 * padding;
    result.size.height += 2 * padding;
    return result;
}
} // namespace

bool outputRegionReadsOtherLayers(const Layer &layer) {
    if (layer.filters().size() != 1) {
        return false;
    }
    return dynamic_cast<const GlassBackgroundFilter *>(layer.filters()[0].get()) != nullptr;
}

double chainInputMargin(const Layer &layer) {
    double margin = 0;
    for (const auto &filter : layer.filters()) {
        margin = std::max(margin, filter->inputMargin());
    }
    return std::isfinite(margin) ? margin : 0;
}

double chainRegionOfInterestOutset(const Layer &layer, double pixel) {
    const FilterChain chain = prepareFilters(layer);
    const Rect probe{0, 0, 1, 1};
    double reach = 0;
    // An image shadow runs after the filter chain, expanding the request backward by the shadow reach.
    if (layerHasImageShadow(layer)) {
        const Rect region = imageShadowMappedBounds(probe, layer, false);
        reach += std::max({0.0, probe.origin.x - region.origin.x, probe.origin.y - region.origin.y,
            region.origin.x + region.size.width - 1, region.origin.y + region.size.height - 1});
    }
    for (const auto &node : chain.nodes) {
        const Rect region = standardized(FilterNode{&node}.propagateRoi(probe, layer, pixel));
        reach += std::max({0.0, probe.origin.x - region.origin.x, probe.origin.y - region.origin.y,
            region.origin.x + region.size.width - 1, region.origin.y + region.size.height - 1});
    }
    return std::isfinite(reach) ? reach : std::numeric_limits<double>::infinity();
}

bool layerDrawsOverBounds(const Layer &layer) {
    // An SDF layer's own bounds never enter its field's domain; its elements' domain does (`sdfField`).
    if (dynamic_cast<const SDFLayer *>(&layer)) {
        return false;
    }
    if (const auto *gradient = dynamic_cast<const GradientLayer *>(&layer)) {
        return !gradient->colors().empty();
    }
    return layer.capturesBackdrop();
}

double chainReach(const Layer &layer) {
    double reach = 0;
    for (const auto &filter : layer.filters()) {
        const Rect probe{0, 0, 1, 1};
        const Rect grown = standardized(filter->outputBounds(probe));
        const double growth = std::max(
            {0.0,
             probe.origin.x - grown.origin.x,
             probe.origin.y - grown.origin.y,
             grown.origin.x + grown.size.width - 1,
             grown.origin.y + grown.size.height - 1}
        );
        reach += std::max(0.0, filter->inputMargin()) + growth;
    }
    return std::isfinite(reach) ? reach : std::numeric_limits<double>::infinity();
}

std::optional<Rect> layerClipBounds(const Layer &layer, const ContextMapping &mapping) {
    if (!clipsToBoundsInOwnSpace(layer)) {
        return std::nullopt;
    }
    Rect bounds = layer.bounds();
    if (!isNull(bounds)) {
        bounds = mapping.apply(standardized(bounds));
    }
    return bounds == unboundedRect ? std::nullopt : std::optional<Rect>(bounds);
}

std::optional<Rect>
layerClipBounds(const Layer &layer, const ContextMapping &mapping, std::optional<Rect> clip) {
    if (!clipsToBoundsInOwnSpace(layer)) {
        return clip;
    }
    const auto bounds = layerClipBounds(layer, mapping);
    const Rect result = intersected(clip.value_or(unboundedRect), bounds.value_or(unboundedRect));
    return result == unboundedRect ? std::nullopt : std::optional<Rect>(result);
}

LayerGeometry::LayerGeometry(ProjectionBounds bounds, ProjectionBounds contentBounds)
    : bounds_(rectForBounds(bounds)), boundingBox_(united(bounds_, rectForBounds(contentBounds))) {}

LayerGeometry::LayerGeometry(const Layer &layer, ProjectionBounds contentBounds)
    : bounds_(rectForBounds({ProjectionBoundsKind::Finite, layer.bounds()})),
      boundingBox_(
          layerDrawsOverBounds(layer) ? united(bounds_, rectForBounds(contentBounds))
                                      : united(nullRect, rectForBounds(contentBounds))
      ) {
    boundingBox_ = united(boundingBox_, rectForBounds(layerShadowBounds(layer)));
    // A backdrop layer's subclass bounds join its own: what its draw-up covers and its capture region joins.
    if (const auto *backdrop = dynamic_cast<const BackdropLayer *>(&layer); backdrop && backdrop->boundsAreVisible()) {
        if (const auto own = backdrop->getBounds()) {
            boundingBox_ = united(boundingBox_, standardized(*own));
        }
    }
}

LayerGeometry::LayerGeometry(Rect bounds, ProjectionBounds contentBounds)
    : LayerGeometry(boundsForRect(bounds), contentBounds) {}

void LayerGeometry::includeSublayer(const Layer &layer, ProjectionBounds bounds) {
    includeSublayer(
        layer.geometryTransform(), layer.anchor(), layer.position(), layer.layoutOrigin(), bounds
    );
}

void LayerGeometry::includeSublayer(
    const Transform3D &geometryTransform,
    Point anchor,
    Point position,
    Point layoutOrigin,
    ProjectionBounds bounds
) {
    if (bounds.kind == ProjectionBoundsKind::Empty) {
        return;
    }
    Rect translated;
    if (geometryTransform == Transform3D{}) {
        translated = standardized(rectForBounds(bounds));
        translated.origin.x += layoutOrigin.x;
        translated.origin.y += layoutOrigin.y;
    } else {
        translated = rectForBounds(projectedBounds(bounds, projection(geometryTransform, anchor, position)));
    }
    boundingBox_ = united(boundingBox_, translated);
}

void LayerGeometry::includeSublayerFrame(ProjectionBounds frame) {
    if (frame.kind == ProjectionBoundsKind::Empty) {
        return;
    }
    boundingBox_ = united(boundingBox_, rectForBounds(frame));
}

bool LayerGeometry::applyFiltersAndClip(const Layer &layer, double renderScale, const Layer *scopeRoot) {
    bool backdropOutputCropped = false;
    rasterBox_.reset();
    filterInputBox_.reset();
    const FilterChain chain = prepareFilters(layer);
    if (!chain.empty() && !isNull(boundingBox_) && boundingBox_.size.width != 0 && boundingBox_.size.height != 0) {
        filterInputBox_ = clipsToBoundsInOwnSpace(layer) ? intersected(boundingBox_, bounds_) : boundingBox_;
        // The chain's domain: each node maps its input's.
        Rect grown = boundingBox_;
        for (const auto &node : chain.nodes) {
            grown = FilterNode{&node}.computeDod(grown, layer);
        }
        const auto *glass = layer.filters().size() == 1 && layer.capturesBackdrop()
            ? dynamic_cast<const GlassBackgroundFilter *>(layer.filters()[0].get()) : nullptr;
        if (glass) {
            const auto *backdrop = dynamic_cast<const BackdropLayer *>(&layer);
            const Rect backdropBounds = backdrop ? backdrop->getBounds().value_or(Rect{}) : standardized(bounds_);
            boundingBox_ = glass->domainOfDefinition(standardized(boundingBox_), standardized(bounds_), backdropBounds);
        } else if (layer.capturesBackdrop()) {
            if (!contains(boundingBox_, grown)) {
                const double margin = chainInputMargin(layer);
                Rect expanded = standardized(boundingBox_);
                expanded.origin.x -= margin;
                expanded.origin.y -= margin;
                expanded.size.width += 2 * margin;
                expanded.size.height += 2 * margin;
                backdropOutputCropped = !contains(expanded, grown);
            }
            // Map the layer's bounds through each filter's domain; a filter domain narrower than the box
            // (such as an explicit blur clip) confines the backdrop region, while a wider domain leaves it unchanged.
            if (!contains(grown, boundingBox_)) {
                boundingBox_ = intersected(boundingBox_, grown);
            }
        } else {
            boundingBox_ = grown;
        }
    }
    if (const auto region = opticalOutputRegion(layer, renderScale, scopeRoot)) {
        boundingBox_ = intersected(boundingBox_, *region);
    }
    // An image shadow's node: the input's domain united with the shadow's, or infinite with `invertsShadow`;
    // the layer's surface keeps the input's (`rasterBox`).
    if (layerHasImageShadow(layer) && !isNull(boundingBox_) && boundingBox_.size.width != 0 && boundingBox_.size.height != 0) {
        rasterBox_ = boundingBox_;
        boundingBox_ = layer.invertsShadow() ? unboundedRect : united(boundingBox_, imageShadowMappedBounds(boundingBox_, layer, true));
    }
    // Filter growth precedes clipping; backdrop captures retain their original window. A meshed layer's
    // bounds clip the mesh's output, not its group (`clipsToBoundsInOwnSpace`).
    if (clipsToBoundsInOwnSpace(layer)) {
        boundingBox_ = intersected(boundingBox_, bounds_);
        if (rasterBox_) {
            rasterBox_ = intersected(*rasterBox_, bounds_);
        }
    }
    return backdropOutputCropped;
}

ProjectionBounds LayerGeometry::boundingBox() const {
    return boundsForRect(boundingBox_);
}

} // namespace ipr::rendering
