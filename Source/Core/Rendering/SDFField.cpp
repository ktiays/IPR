//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/SDFField.h"
#include "Rendering/ContinuousCorner.h"
#include "Rendering/Projection.h"
#include "Rendering/RectGeometry.h"
#include "Rendering/PortalReplay.h"
#include "Scene/PortalLayer.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>

namespace ipr::rendering {

namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();

/// Computes the effect's reach beyond (`outer`) and inside (`inner`) the contour.
SDFPadding effectReach(const SDFEffect &effect) {
    return std::visit([](const auto &value) -> SDFPadding {
        using Effect = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<Effect, SDFVisualizationEffect>) {
            return {200, 200};
        } else if constexpr (std::is_same_v<Effect, SDFOutputEffect>) {
            return {value.maximum, -value.minimum};
        } else if constexpr (std::is_same_v<Effect, SDFGlassDisplacementEffect>) {
            return {-value.maskOffset, kInfinity};
        } else {
            const double scale = std::max(value.diffuseHeightScale, 1.0);
            const double key = value.global ? value.keyHeightScale + value.keyHeightOffset : value.keyHeight;
            const double fill = value.global ? value.fillHeightScale + value.fillHeightOffset : value.fillHeight;
            return {1, std::max(key * scale, fill * scale)};
        }
    }, effect);
}

void ownLinearPart(
    const Layer &layer,
    const std::optional<Transform3D> &replayTransform,
    double &a,
    double &b,
    double &c,
    double &d
) {
    const Transform3D &transform = replayTransform ? *replayTransform : layer.transform();
    a = transform.m11;
    b = transform.m12;
    c = transform.m21;
    d = transform.m22;
}

bool rectanglesMeet(const Rect &first, const Rect &second) {
    return first.origin.x < second.origin.x + second.size.width && second.origin.x < first.origin.x + first.size.width &&
        first.origin.y < second.origin.y + second.size.height && second.origin.y < first.origin.y + first.size.height;
}

Rect boundingBox(const std::array<Point, 4> &points) {
    double minX = points[0].x;
    double minY = points[0].y;
    double maxX = minX;
    double maxY = minY;
    for (const auto &point : points) {
        minX = std::min(minX, point.x);
        minY = std::min(minY, point.y);
        maxX = std::max(maxX, point.x);
        maxY = std::max(maxY, point.y);
    }
    return {minX, minY, maxX - minX, maxY - minY};
}

/// A layer's frame transform, its space to its superlayer's.
ProjectionMatrix layerFrame(const Layer &layer) {
    return projection(layer.geometryTransform(), layer.anchor(), layer.position());
}

struct Collected {
    const SDFElementLayer *layer;
    SDFAffine placement;
    std::optional<Transform3D> replayTransform;
};

bool collect(const Layer &parent, const ProjectionMatrix &toField, std::vector<Collected> &elements,
    std::vector<const Layer *> &portals);

bool collectLayer(
    const Layer &layer,
    const ProjectionMatrix &matrix,
    const std::optional<Transform3D> &replayTransform,
    std::vector<Collected> &elements,
    std::vector<const Layer *> &portals
) {
    if (const auto *element = dynamic_cast<const SDFElementLayer *>(&layer)) {
        if (std::abs(matrix[2]) > 1e-12 || std::abs(matrix[5]) > 1e-12 || !(matrix[8] > 0)) {
            return false;
        }
        const double w = matrix[8];
        elements.push_back(
            {element,
             {matrix[0] / w, matrix[1] / w, matrix[3] / w, matrix[4] / w, matrix[6] / w, matrix[7] / w},
             replayTransform}
        );
        return true;
    }
    if (const auto *portal = dynamic_cast<const PortalLayer *>(&layer)) {
        const auto source = portal->sourceLayer();
        // A portal reached again inside its own replay is not followed (a recursive portal draws
        // nothing, `SceneSnapshot`).
        if (source && std::find(portals.begin(), portals.end(), portal) == portals.end()) {
            portals.push_back(portal);
            const auto &bounds = source->bounds();
            const double x = bounds.origin.x;
            const double y = bounds.origin.y;
            PortalReplayScene scene;
            scene.corners = {
                Point{x, y},
                Point{bounds.size.width + x, y},
                Point{bounds.size.width + x, bounds.size.height + y},
                Point{x, bounds.size.height + y}
            };
            scene.portalFrame = layerFrame(*portal);
            const auto replay = portalReplayPlacement(*portal, *source, scene);
            const auto transform = replayGeometryTransform(*source, replay);
            const ProjectionMatrix replayMatrix =
                multiply(matrix, projection(transform, replayAnchor(*source, replay), replay.position));
            const bool collected = collectLayer(*source, replayMatrix, replay.transform, elements, portals);
            portals.pop_back();
            if (!collected) {
                return false;
            }
        }
    }
    return collect(layer, matrix, elements, portals);
}

/// Collects element layers in drawing order with their placement in the SDF layer; non-element
/// layers are walked recursively, while element layers are treated as leaves.
bool collect(const Layer &parent, const ProjectionMatrix &toField, std::vector<Collected> &elements,
    std::vector<const Layer *> &portals) {
    for (const auto &sublayer : parent.sublayers()) {
        const ProjectionMatrix matrix =
            multiply(toField, projection(sublayer->geometryTransform(), sublayer->anchor(), sublayer->position()));
        if (!collectLayer(*sublayer, matrix, std::nullopt, elements, portals)) {
            return false;
        }
    }
    return true;
}

} // namespace

std::optional<Rect>
sdfRasterDomain(const SDFField &field, const ContextMapping &mapping, double renderScale) {
    std::optional<Rect> result;
    for (const auto &element : field.elements) {
        const Rect domain = mapping.apply(element.domain);
        const auto edge = [&](double value, bool maximum) {
            value *= renderScale;
            if (element.antialiasesEdges) {
                value = maximum ? std::ceil(value) : std::floor(value);
            }
            return static_cast<double>(std::floor(static_cast<float>(value) + 0.5f));
        };
        const double left = edge(domain.origin.x, false);
        const double top = edge(domain.origin.y, false);
        const double right = edge(domain.origin.x + domain.size.width, true);
        const double bottom = edge(domain.origin.y + domain.size.height, true);
        if (right > left && bottom > top) {
            result = united(result, Rect{left, top, right - left, bottom - top});
        }
    }
    return result;
}

SDFPadding sdfPadding(const SDFLayer &layer) {
    const double base = layer.smoothness() + kSDFGaussianExpansion * layer.gaussianRadius();
    const SDFPadding reach = effectReach(layer.effect());
    const double offset = layer.effectOffset();
    SDFPadding padding{base + reach.outer, base + reach.inner};
    if (offset > 0) {
        padding.inner += offset;
    } else {
        padding.outer -= offset;
    }
    return padding;
}

std::optional<SDFField> sdfField(const SDFLayer &layer, std::optional<SDFPadding> padding) {
    std::vector<Collected> collected;
    std::vector<const Layer *> portals;
    if (!collect(layer, translation(0, 0), collected, portals)) {
        return std::nullopt;
    }
    SDFField field;
    field.padding = padding.value_or(sdfPadding(layer));
    // Outer quad padding is clamped to [1, 4096]; inner padding expands to 4096 when blurred or
    // blending multiple elements (subtractions swap the two).
    const bool blends = collected.size() > 1;
    const double outerDraw = std::clamp(field.padding.outer, 1.0, kSDFPaddingLimit);
    const double innerDraw = layer.gaussianRadius() > 0 || blends ? kSDFPaddingLimit : field.padding.inner;
    for (const auto &[elementLayer, placement, replayTransform] : collected) {
        SDFElement element;
        element.placement = placement;
        element.antialiasesEdges =
            elementLayer->allowsEdgeAntialiasing() && elementLayer->edgeAntialiasingMask() != 0;
        element.rect = standardized(elementLayer->bounds());
        element.ovalization = elementLayer->gradientOvalization();
        double a = 1;
        double b = 0;
        double c = 0;
        double d = 1;
        ownLinearPart(*elementLayer, replayTransform, a, b, c, d);
        const double m = std::max(std::hypot(b, d), std::hypot(a, c));
        if (!(m > 0)) {
            continue;
        }
        const double s = (a * d - b * c) / m;
        element.distanceScale = s;
        element.gradientMatrix = {d / m, -b / m, -c / m, a / m};
        const bool subtraction = elementLayer->operation() == SDFElementOperation::Subtraction;
        const double grow = subtraction ? std::clamp(innerDraw, 1.0, kSDFPaddingLimit) : outerDraw;
        const double depth = subtraction ? field.padding.outer : innerDraw;
        const double halfWidth = element.rect.size.width * 0.5;
        const double halfHeight = element.rect.size.height * 0.5;
        element.halfSize = {halfWidth * s, halfHeight * s};
        // Radii by quadrant: (+x, +y) bottom right, (−x, +y) bottom left, (+x, −y) top right,
        // (−x, −y) top left; each at least 0.01.
        const auto &radii = elementLayer->cornerRadii();
        const std::array<double, 4> byQuadrant{
            std::max(radii.bottomRight, 0.01), std::max(radii.bottomLeft, 0.01), std::max(radii.topRight, 0.01),
            std::max(radii.topLeft, 0.01)};
        const bool continuous = elementLayer->cornerCurve() == CornerCurve::Continuous;
        element.perCorner = byQuadrant[0] != byQuadrant[1] || byQuadrant[1] != byQuadrant[2] || byQuadrant[2] != byQuadrant[3];
        double radiusExtent = 0;
        for (size_t corner = 0; corner < 4; ++corner) {
            const double scaled = byQuadrant[corner] * s;
            element.radii[corner] = continuous ? -scaled : scaled;
            radiusExtent = std::max(radiusExtent, scaled);
        }
        if (continuous) {
            radiusExtent *= kContinuousCornerExpansion;
        }
        if (!element.perCorner && continuous) {
            const double extent = byQuadrant[0] * s * kContinuousCornerExpansion;
            for (size_t axis = 0; axis < 2; ++axis) {
                element.blend[axis] = continuousCornerCircularBlendForExpandedRadius(2.0 * element.halfSize[axis], extent);
            }
        }
        // The quad: the rectangle grown by the padding over s in the element's space.
        const double localGrow = grow / s;
        const double minX = element.rect.origin.x - localGrow;
        const double minY = element.rect.origin.y - localGrow;
        const double maxX = element.rect.origin.x + element.rect.size.width + localGrow;
        const double maxY = element.rect.origin.y + element.rect.size.height + localGrow;
        const std::array<Point, 4> local{Point{minX, minY}, Point{maxX, minY}, Point{maxX, maxY}, Point{minX, maxY}};
        const double centerX = element.rect.origin.x + halfWidth;
        const double centerY = element.rect.origin.y + halfHeight;
        for (size_t corner = 0; corner < 4; ++corner) {
            element.quad[corner] = placement.apply(local[corner]);
            element.quadCoordinates[corner] = {(local[corner].x - centerX) * s, (local[corner].y - centerY) * s};
        }
        // One part when the padding and the largest corner reach the quad's larger half size; otherwise nine,
        // inset per axis by that reach up to the half size, whose centre is drawn only while the largest
        // corner is shallower than the depth read.
        const double reach = radiusExtent + grow;
        const double outsetHalfWidth = element.halfSize[0] + grow;
        const double outsetHalfHeight = element.halfSize[1] + grow;
        if (reach < std::max(outsetHalfWidth, outsetHalfHeight)) {
            element.nineParts = true;
            element.partInset = {std::min(reach, outsetHalfWidth), std::min(reach, outsetHalfHeight)};
            element.drawsCenter = radiusExtent < depth;
        }
        const std::array<Point, 4> placed{placement.apply({element.rect.origin.x, element.rect.origin.y}),
            placement.apply({element.rect.origin.x + element.rect.size.width, element.rect.origin.y}),
            placement.apply({element.rect.origin.x + element.rect.size.width, element.rect.origin.y + element.rect.size.height}),
            placement.apply({element.rect.origin.x, element.rect.origin.y + element.rect.size.height})};
        const Rect box = boundingBox(placed);
        element.domain = {box.origin.x - field.padding.outer, box.origin.y - field.padding.outer,
            box.size.width + 2 * field.padding.outer, box.size.height + 2 * field.padding.outer};
        if (subtraction) {
            element.blendMode = SDFElementBlend::Subtraction;
        } else if (field.elements.empty()) {
            element.blendMode = SDFElementBlend::Write;
        } else {
            element.blendMode = SDFElementBlend::Write;
            for (const auto &earlier : field.elements) {
                if (rectanglesMeet(earlier.domain, element.domain)) {
                    element.blendMode = SDFElementBlend::Union;
                    break;
                }
            }
        }
        if (element.domain.size.width > 0 && element.domain.size.height > 0) {
            field.domain = united(field.domain, element.domain);
        }
        field.elements.push_back(element);
    }
    field.inlinesElement = field.elements.size() == 1 && field.elements.front().blendMode != SDFElementBlend::Subtraction &&
        !(layer.gaussianRadius() > 0);
    return field;
}

SDFInlineElement sdfInlineElement(const SDFElement &element, const ContextMapping &mapping) {
    SDFInlineElement result;
    result.halfSize = element.halfSize;
    result.radii = element.radii;
    result.perCorner = element.perCorner;
    result.blend = element.blend;
    result.ovalization = element.ovalization;
    result.gradientMatrix = element.gradientMatrix;
    // Target point → SDF layer point: (t − mapX(0)) / scaleX per axis.
    const double ox = mapping.mapX(0);
    const double oy = mapping.mapY(0);
    const double sx = mapping.scaleX;
    const double sy = mapping.scaleY;
    // SDF layer point → element point: the placement's inverse.
    const SDFAffine &p = element.placement;
    const double det = p.a * p.d - p.b * p.c;
    if (!(std::abs(det) > 0) || !(sx > 0) || !(sy > 0)) {
        return result;
    }
    const double ia = p.d / det;
    const double ib = -p.b / det;
    const double ic = -p.c / det;
    const double id = p.a / det;
    const double itx = -(ia * p.tx + ic * p.ty);
    const double ity = -(ib * p.tx + id * p.ty);
    const double s = element.distanceScale;
    const double centerX = element.rect.origin.x + element.rect.size.width * 0.5;
    const double centerY = element.rect.origin.y + element.rect.size.height * 0.5;
    // e = s (inverse (L) − center), L = ((t.x − ox) / sx, (t.y − oy) / sy).
    const double a = s * ia / sx;
    const double b = s * ib / sx;
    const double c = s * ic / sy;
    const double d = s * id / sy;
    const double tx = s * (ia * (-ox / sx) + ic * (-oy / sy) + itx - centerX);
    const double ty = s * (ib * (-ox / sx) + id * (-oy / sy) + ity - centerY);
    result.targetToElement = {a, b, c, d, tx, ty};
    return result;
}

Size sdfFieldRenderExtent(
    const SDFField &field,
    const ContextMapping &mapping,
    double renderScale,
    Size drawablePixelSize,
    size_t allocatedWidth,
    size_t allocatedHeight
) {
    double right = drawablePixelSize.width;
    double bottom = drawablePixelSize.height;
    if (const auto domain = sdfRasterDomain(field, mapping, renderScale)) {
        right = std::max(right, domain->origin.x + domain->size.width);
        bottom = std::max(bottom, domain->origin.y + domain->size.height);
    }
    return Size{std::min<double>(allocatedWidth, right + 1), std::min<double>(allocatedHeight, bottom + 1)};
}

bool sdfEffectNormalizesDistance(const SDFField &field, const SDFLayer &layer) {
    if (layer.gaussianRadius() > 0) {
        return true;
    }
    for (const auto &element : field.elements) {
        if (element.blendMode != SDFElementBlend::Write) {
            return true;
        }
    }
    return false;
}

BlurPassSequence sdfGaussianBlurSequence(
    float sigmaX,
    float sigmaY,
    const PixelBounds &fieldBounds,
    int32_t fieldAllocatedWidth,
    int32_t fieldAllocatedHeight,
    const PixelBounds &domain,
    const BlurCapabilities &capabilities
) {
    // SDF field Gaussian blur: replicate edges, prefilter per axis, resolve field within domain
    // scissor using RGBA16Float intermediate levels.
    BlurParameters parameters;
    parameters.sigmaX = sigmaX;
    parameters.sigmaY = sigmaY;
    parameters.edgeMode = BlurEdgeMode::replicate;
    parameters.fieldScissor = domain;
    parameters.prefilteredPerAxis = true;
    parameters.resolvesField = true;
    parameters.requestsFloatLevels = true;
    BlurSurfaces surfaces;
    surfaces.sourceBounds = fieldBounds;
    surfaces.sourceAllocatedWidth = fieldAllocatedWidth;
    surfaces.sourceAllocatedHeight = fieldAllocatedHeight;
    surfaces.destinationBounds = domain;
    surfaces.destinationClip = {domain};
    surfaces.requestsFinalScale = true;
    surfaces.compositeFunction = BlurCompositeFunction::source;
    return createBlurPassSequence(parameters, surfaces, capabilities);
}

} // namespace ipr::rendering
