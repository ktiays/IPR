//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/RectGeometry.h"
#include <cmath>


namespace ipr::rendering {

void FrameBuilder::appendGradientContents(
    size_t node,
    const RenderContext &context,
    ContentList &contents,
    FrameTraversalBackend &backend
) {
    const auto &layer = scene_.layers()[node];
    if (!scene_.nodes()[node].hasGradient) {
        return;
    }
    const auto *gradient = static_cast<const GradientLayer *>(layer.get());
    const Rect bounds = standardized(layer->bounds());
    if (!(bounds.size.width > 0) || !(bounds.size.height > 0)) {
        return;
    }
    auto &cached = gradientMaps_[layer];
    if (!cached.surface || !cached.map || cached.revision != gradient->colorMapRevision()) {
        auto map = createGradientColorMap(*gradient);
        if (!map) {
            return;
        }
        if (cached.surface && backend.updateGradientColorMapSurface(cached.surface, *map)) {
            cached.revision = gradient->colorMapRevision();
            cached.map = std::move(map);
        } else {
            SurfaceRef surface = backend.createGradientColorMapSurface(*map, context.frameMetrics.get());
            if (!surface) {
                gradientDiagnostics_.report(DiagnosticLevel::Error, "GradientLayer", "the colour map surface could not be allocated");
                gradientMaps_.erase(layer);
                contents.push_back(renderStateEntry(layer, RenderState::Failed, colorEncoding()));
                return;
            }
            cached = {gradient->colorMapRevision(), std::move(map), std::move(surface)};
        }
    }

    // The fill covers the bounds, with the content's edge antialiasing.
    const double renderScale = context.renderScale;
    Rect frame = context.mapping.apply(bounds);
    Rect unitRect{0, 0, 1, 1};
    const uint8_t edgeMask = layer->allowsEdgeAntialiasing() ? layer->edgeAntialiasingMask() : 0;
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
        const double unitsPerPointX = 1 / frame.size.width;
        const double unitsPerPointY = 1 / frame.size.height;
        unitRect = {(x0 - rectMinX(frame)) * unitsPerPointX, (y0 - rectMinY(frame)) * unitsPerPointY,
            (x1 - x0) * unitsPerPointX, (y1 - y0) * unitsPerPointY};
        frame = {x0, y0, x1 - x0, y1 - y0};
    }
    // Draw nothing when the clip misses the layer's device bounds.
    if (!cropRenderContent(frame, unitRect, context.clipRect ? cropBounds(*context.clipRect) : std::nullopt)) {
        return;
    }
    std::array<float, 4> edgeCoverage{-1.0f, -1.0f, -1.0f, -1.0f};
    if (edgeMask != 0) {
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

    if (!cached.draw || cached.drawRevision != layer->localRevision()) {
        auto draw = std::make_shared<GradientDraw>(gradientDraw(*gradient, bounds.size));
        draw->colorMap = cached.map;
        cached.draw = std::move(draw);
        cached.drawRevision = layer->localRevision();
    }
    auto entry = std::make_shared<RenderContent>();
    entry->layer = layer;
    entry->surface = cached.surface;
    entry->frame = frame;
    entry->atlasRect = unitRect;
    entry->sampleRect = {0, 0, 1, 1};
    entry->opacity = context.opacity;
    entry->tint = context.tint;
    entry->encoding = colorEncoding();
    entry->edgeCoverage = edgeCoverage;
    entry->gradientDraw = cached.draw;
    entry->state = RenderState::Ready;
    // The fill is rounded with the layer's corners whether or not it clips to its bounds (the fill functions
    // take the layer's corner radius, radii and curve).
    if (const auto clip = roundedBoundsClip(*layer, context.mapping)) {
        appendRoundedClip(*entry, *clip);
    }
    contents.push_back(std::move(entry));
}

void FrameBuilder::collectGradientResources() {
    std::erase_if(gradientMaps_, [](const auto &entry) {
        return entry.first.expired();
    });
}

void FrameBuilder::discardGradientResources() {
    gradientMaps_.clear();
}

std::vector<SurfaceRef> FrameBuilder::gradientSurfaces() const {
    std::vector<SurfaceRef> surfaces;
    surfaces.reserve(gradientMaps_.size());
    for (const auto &[layer, entry] : gradientMaps_) {
        if (entry.surface) {
            surfaces.push_back(entry.surface);
        }
    }
    return surfaces;
}

} // namespace ipr::rendering
