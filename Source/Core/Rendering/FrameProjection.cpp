//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/Projection.h"
#include "Rendering/RectGeometry.h"
#include "Scene/PortalLayer.h"
#include <algorithm>
#include <cmath>
#include <functional>

namespace ipr::rendering {

namespace {

/// The clip a context sets for `bounds` (`RenderContext::setClipBounds` of the Metal backend): none
/// for the infinite rect, otherwise the rect, the null rect included.
void setClipBounds(RenderContext &context, const Rect &bounds) {
    if (isInfiniteRect(bounds)) {
        context.clipRect.reset();
    } else {
        context.clipRect = bounds;
    }
}

/// The context's clip as a rect: the infinite rect for none.
Rect clipBounds(const RenderContext &context) {
    return context.clipRect ? *context.clipRect : infiniteRect();
}

/// The visible part of `rect` mapped through `matrix` within `clip`, as a rect (null for nothing,
/// infinite for unbounded).
Rect visibleRect(const Rect &rect, const ProjectionMatrix &matrix, const Rect &clip) {
    return rectForProjectionBounds(visibleBounds(projectionBoundsForRect(rect), matrix, projectionBoundsForRect(clip)));
}

/// The edges (min x, min y, max x, max y) of `rect` in single precision.
std::array<float, 4> edges(const Rect &rect) {
    return {(float)rectMinX(rect), (float)rectMinY(rect), (float)rectMaxX(rect), (float)rectMaxY(rect)};
}


/// The pixel edges of `read` (list points) in `target`, floored and ceiled, inside its extent;
/// nothing when less than a pixel.
std::optional<std::array<float, 4>> pixelRegion(const Rect &read, const CaptureTarget &target, double renderScale) {
    const double boundMinX = target.groupSurface ? std::max(0.0, static_cast<double>(target.surfaceRect.minX)) : 0.0;
    const double boundMinY = target.groupSurface ? std::max(0.0, static_cast<double>(target.surfaceRect.minY)) : 0.0;
    const double boundMaxX = target.groupSurface
        ? std::min(static_cast<double>(target.pixelSize.width), static_cast<double>(target.surfaceRect.maxX))
        : static_cast<double>(target.pixelSize.width);
    const double boundMaxY = target.groupSurface
        ? std::min(static_cast<double>(target.pixelSize.height), static_cast<double>(target.surfaceRect.maxY))
        : static_cast<double>(target.pixelSize.height);
    const double minX = std::max(boundMinX, std::floor(rectMinX(read) * renderScale));
    const double minY = std::max(boundMinY, std::floor(rectMinY(read) * renderScale));
    const double maxX = std::min(boundMaxX, std::ceil(rectMaxX(read) * renderScale));
    const double maxY = std::min(boundMaxY, std::ceil(rectMaxY(read) * renderScale));
    if (maxX - minX < 1 || maxY - minY < 1) {
        return std::nullopt;
    }
    return std::array<float, 4>{(float)minX, (float)minY, (float)maxX, (float)maxY};
}

} // namespace

// MARK: - Capture regions

Rect projectionCaptureBounds(const ContentList &contents) {
    Rect bounds = nullRect();
    for (const auto &entry : contents) {
        bounds = unionRects(bounds, entry->frame);
        if (const auto &group = entry->deferredGroup) {
            Rect childBounds = projectionCaptureBounds(group->children);
            if (group->projection) {
                childBounds = visibleRect(childBounds, *group->projection, infiniteRect());
            }
            if (!isNullRect(childBounds)) {
                // Children drawn in place lie in this list's space; a raster's, in the raster's.
                const Point origin = group->drawsChildrenInPlace() ? Point{0, 0} : group->rasterRect.origin;
                bounds = unionRects(bounds, offsetRect(childBounds, origin.x, origin.y));
            }
            if (group->capturesBackdrop) {
                bounds = unionRects(bounds, insetRect(group->rasterRect, -group->targetMargin(), -group->targetMargin()));
            }
        }
    }
    return bounds;
}

Rect projectionReadRect(const DeferredGroup &group, double renderScale) {
    Rect captureBounds = projectionCaptureBounds(group.children);
    if (isNullRect(captureBounds) || isEmptyRect(captureBounds)) {
        return nullRect();
    }
    if (group.context.renderScale > 0) {
        const double localPixel = 1 / group.context.renderScale;
        captureBounds = insetRect(captureBounds, -localPixel, -localPixel);
    }
    const auto matrix = fusedMultiply(translation(group.rasterRect.origin.x, group.rasterRect.origin.y), *group.projection);
    const Rect read = visibleRect(captureBounds, matrix, infiniteRect());
    if (isNullRect(read) || isEmptyRect(read)) {
        return nullRect();
    }
    const double pixel = 1 / renderScale;
    return insetRect(read, -pixel, -pixel);
}

std::optional<std::array<float, 4>> fullCaptureRegion(const DeferredGroup &group, const CaptureTarget &capture, double renderScale) {
    // A glass backdrop uses its bounded capture limit; other backdrops capture their raster rect
    // dilated by their margin.
    const Rect limit = rectForProjectionBounds(group.captureLimit);
    const Rect captured = isNullRect(limit) ? insetRect(group.rasterRect, -group.targetMargin(), -group.targetMargin()) : limit;
    return pixelRegion(offsetRect(captured, capture.offset.x, capture.offset.y), capture, renderScale);
}

std::optional<std::array<float, 4>> accumulatorRegion(const DeferredGroup &group, const CaptureTarget &capture, double renderScale) {
    std::optional<std::array<float, 4>> covered;
    const auto add = [&](const std::optional<std::array<float, 4>> &region) {
        if (!region) {
            return;
        }
        if (!covered) {
            covered = region;
            return;
        }
        auto &value = *covered;
        value = {std::fmin(value[0], (*region)[0]), std::fmin(value[1], (*region)[1]),
            std::fmax(value[2], (*region)[2]), std::fmax(value[3], (*region)[3])};
    };
    const std::function<void(const DeferredGroup &, const CaptureTarget &)> visit = [&](const DeferredGroup &current, const CaptureTarget &target) {
        if (current.capturesBackdrop) {
            add(fullCaptureRegion(current, target, renderScale));
        }
        if (current.projection) {
            const Rect read = offsetRect(projectionReadRect(current, renderScale), target.offset.x, target.offset.y);
            if (!isNullRect(read)) {
                add(pixelRegion(read, target, renderScale));
            }
            return;
        }
        CaptureTarget inner = target;
        if (!current.drawsChildrenInPlace()) {
            inner.offset = Point{target.offset.x + rectMinX(current.rasterRect), target.offset.y + rectMinY(current.rasterRect)};
        }
        for (const auto &child : current.children) {
            if (child && child->deferredGroup) {
                visit(*child->deferredGroup, inner);
            }
        }
    };
    visit(group, capture);
    return covered;
}

// MARK: - Projection

bool projectionMinifies(const ProjectionMatrix &inverse, const RenderContent &source) {
    const double w = inverse[8];
    if (!std::isfinite(w) || w == 0 || inverse[2] != 0 || inverse[5] != 0) {
        return true;
    }
    const double frameWidth = source.frame.size.width;
    const double frameHeight = source.frame.size.height;
    if (!(frameWidth > 0) || !(frameHeight > 0) || !source.surface) {
        return true;
    }
    const double texelsPerPointX = source.sampleRect.size.width * source.surface->description().allocatedWidth / frameWidth;
    const double texelsPerPointY = source.sampleRect.size.height * source.surface->description().allocatedHeight / frameHeight;
    // Rows scale with the source's texel density: M maps a target pixel step to source texels.
    const double m00 = inverse[0] / w * texelsPerPointX;
    const double m01 = inverse[3] / w * texelsPerPointX;
    const double m10 = inverse[1] / w * texelsPerPointY;
    const double m11 = inverse[4] / w * texelsPerPointY;
    const double a = m00 * m00 + m10 * m10;
    const double b = m00 * m01 + m10 * m11;
    const double d = m01 * m01 + m11 * m11;
    const double largest = (a + d + std::sqrt(std::max(0.0, (a - d) * (a - d) + 4 * b * b))) / 2;
    return !std::isfinite(largest) || largest > 1.0 + 1e-9;
}

ContentList FrameBuilder::renderProjectedLayer(size_t node, const RenderContext &context, FrameTraversalBackend &backend) {
    const auto &layer = scene_.layers()[node];
    if (isUnsupported(layer)) {
        return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
    }
    RenderContext local = context;
    local.mapping = {};
    local.clipRect.reset();
    local.targetBounds.reset();
    auto contents = reusesProjectionBase(node) ? std::move(results(node)) : renderUntransformedLayer(node, local, backend);
    if (contents.empty()) {
        return {};
    }
    const auto &composition = scene_.composition().nodes[node];
    // A meshed layer draws its group through its mesh, its transform included (`renderMeshedLayer`).
    if (composition.meshed && !composition.deferredProjection) {
        const auto execution = backend.projection();
        return renderMeshedLayer(node, std::move(contents), context, meshLayerToTarget(node, context.mapping), nullptr, *execution);
    }
    // An empty field stays a typed empty for its readers, as `projectContents` keeps it.
    if (contents.size() == 1 && contents.front()->state == RenderState::Empty && contents.front()->encoding.kind == RenderContentKind::Field) {
        return contents;
    }
    const Point anchor = scene_.anchor(node);
    const auto matrix = projection(
        scene_.geometryTransform(node),
        anchor,
        {context.mapping.mapX(anchor.x), context.mapping.mapY(anchor.y)}
    );
    if (composition.deferredProjection) {
        Rect bounds = nullRect();
        for (const auto &entry : contents) {
            bounds = unionRects(bounds, entry->frame);
        }
        Rect projected = visibleRect(bounds, matrix, clipBounds(context));
        std::optional<MeshMatrix> meshToList;
        if (composition.meshed) {
            meshToList = meshLayerToTarget(node, context.mapping);
            ProjectionBounds frame{ProjectionBoundsKind::Empty, {}};
            if (const auto mesh = drawnMeshTransform(*layer)) {
                frame = meshedLayerFrame(
                    *mesh, layer->bounds(), layer->clipToBounds(), {ProjectionBoundsKind::Finite, bounds}, *meshToList
                );
            }
            projected = nullRect();
            if (frame.kind == ProjectionBoundsKind::Finite) {
                projected = frame.rect;
            } else if (frame.kind == ProjectionBoundsKind::Unbounded) {
                projected = clipBounds(context);
            }
            if (!isNullRect(projected) && context.clipRect) {
                projected = intersectRects(projected, *context.clipRect);
            }
            if (isInfiniteRect(projected)) {
                projected = nullRect();
            }
        }
        if (isNullRect(projected) || isEmptyRect(projected)) {
            return {};
        }
        auto group = std::make_shared<DeferredGroup>();
        group->layer = layer;
        group->children = std::move(contents);
        group->context = local;
        group->rasterRect = projected;
        group->clipRect = projectionBoundsForRect(clipBounds(context));
        group->projection = fusedMultiply(translation(-projected.origin.x, -projected.origin.y), matrix);
        group->meshToList = meshToList;
        auto entry = std::make_shared<RenderContent>();
        entry->layer = layer;
        entry->frame = projected;
        entry->deferredGroup = group;
        entry->opacity = 1;
        entry->compositingMode = layer->compositingMode();
        return {entry};
    }
    const auto execution = backend.projection();
    return projectContents(layer, std::move(contents), matrix, context, nullptr, *execution);
}

ContentList FrameBuilder::projectContents(
    const std::shared_ptr<Layer> &layer,
    ContentList contents,
    const ProjectionMatrix &matrix,
    const RenderContext &context,
    const CaptureTarget *capture,
    ProjectionBackend &backend
) {
    RenderContext local = context;
    local.mapping = {};
    local.clipRect.reset();
    local.targetBounds.reset();
    for (const auto &entry : contents) {
        if (entry->state == RenderState::Failed) {
            return {entry};
        }
    }
    // Preserve typed emptiness for consumers such as glass; an empty field is not color.
    if (contents.size() == 1 && contents.front()->state == RenderState::Empty) {
        return contents;
    }
    contents.erase(std::remove_if(contents.begin(), contents.end(), [](const std::shared_ptr<RenderContent> &content) {
        return content->state == RenderState::Empty;
    }), contents.end());
    if (contents.empty()) {
        return {};
    }

    const double scale = context.renderScale;
    std::shared_ptr<RenderContent> source = contents.front();
    const auto &composition = scene_.composition().nodes[context.instance];
    // A transformed backdrop's own entry is a backdrop group: it is drawn through a list, which
    // captures its group from the destination mapped into the layer's space at its first member
    // (`captureBackdrop`), as a backdrop beneath a transformed container is.
    const bool capturesItself = source->deferredGroup && source->deferredGroup->capturesBackdrop;
    // A gradient fill samples its colour map through its coordinate function: it is drawn into the
    // layer's raster, never projected from its map.
    const bool drawsGradient = source->gradientDraw != nullptr;
    // Combine a masked layer's image and mask after the layer's transform: detach the mask here and
    // combine it with the projected result. When an unmasked entry is drawn alongside it, keep the mask in local space.
    auto split = splitLayerMask(contents, layer.get());
    source = contents.front();
    const bool drawsMask = std::any_of(contents.begin(), contents.end(), [](const auto &content) {
        return content->maskDraw != nullptr;
    });
    const auto compositeToSurface = [&](ContentList &list, const CaptureTarget *listCapture, bool updatesSplit)
        -> std::shared_ptr<RenderContent> {
        Rect box = nullRect();
        for (const auto &content : list) {
            box = unionRects(box, content->frame);
        }
        const RasterRect raster = rasterRectForRect(box, scale, maximumTextureDimension_);
        const double x = raster.pixelMinX;
        const double y = raster.pixelMinY;
        const double w = raster.pixelWidth;
        const double h = raster.pixelHeight;
        if (!raster.valid) {
            return renderStateEntry(layer, RenderState::Failed, colorEncoding());
        }
        const SurfaceRef surface = backend.acquireSurface((size_t)w, (size_t)h, local);
        if (!surface) {
            return renderStateEntry(layer, RenderState::Failed, colorEncoding());
        }
        for (auto &content : list) {
            content = offsetEntry(content, -x / scale, -y / scale);
        }
        CaptureTarget inner;
        if (listCapture) {
            inner = *listCapture;
            inner.offset = Point{listCapture->offset.x + x / scale, listCapture->offset.y + y / scale};
        }
        backend.drawList(list, surface, listCapture ? &inner : nullptr, local);
        if (updatesSplit && split) {
            takeDeferredGroupMask(*split, {x / scale, y / scale});
        }
        auto composited = std::make_shared<RenderContent>();
        composited->surface = surface;
        composited->pooled = true;
        composited->frame = {x / scale, y / scale, w / scale, h / scale};
        composited->atlasRect = composited->sampleRect = {
            0, 0, w / (double)surface->description().allocatedWidth, h / (double)surface->description().allocatedHeight
        };
        composited->opacity = 1;
        composited->encoding = colorEncoding();
        return composited;
    };
    // An offscreen layer with an ungrouped image shadow emits both its shadow and its own entry
    // (`appendImageShadowEntries`), so any multi-entry list must be composited before projection.
    if (((!composition.rastersOffscreen() && (!composition.children.empty() || drawsGradient)) ||
         contents.size() > 1 || capturesItself || drawsMask) &&
        !(dynamic_cast<PortalLayer *>(layer.get()) && contents.size() == 1 &&
          source->encoding.kind == RenderContentKind::Field)) {
        source = compositeToSurface(contents, capture, true);
        if (source->state == RenderState::Failed) {
            return {source};
        }
    }

    if (source->deferredGroup) {
        const auto reference = source;
        const auto lists = backend.groupLists(local);
        source = drawDeferredGroup(source->deferredGroup, capture, nullptr, false, *lists);
        if (split) {
            takeDeferredGroupMask(*split, {0, 0});
        }
        if (source) {
            copyRoundedClips(*reference, *source);
        }
        if (const auto shadow = reference->deferredGroup->shadow) {
            reference->deferredGroup->shadow = nullptr;
            ContentList combined;
            appendImageShadowEntries(*layer, source, shadow, combined);
            if (combined.size() > 1) {
                source = compositeToSurface(combined, nullptr, false);
                if (source->state == RenderState::Failed) {
                    return {source};
                }
            } else {
                source = combined.empty() ? nullptr : combined.front();
            }
        }
    } else if (source->referencedOutput) {
        source = resolvedOutput(source, rendererIdentity_, [&] { return backend.errorSurface(); });
    }
    source = backend.materializeSolidFill(source, context);
    if (!source) {
        return {};
    }
    auto projected = projectContent(layer, source, matrix, context, backend);
    // The projection pass was the last read of a source produced here (the raster above or a
    // replayed group).
    if (releasesConsumedSurface(*source)) {
        backend.releaseSurface(source->surface, context);
    }
    if (split) {
        projected = combineSplitLayerMask(std::move(projected), *split, [&](const std::shared_ptr<RenderContent> &mask) {
            return projectContent(layer, mask, matrix, context, backend);
        }, backend, context);
    }
    return projected;
}

ContentList FrameBuilder::projectContent(
    const std::shared_ptr<Layer> &layer,
    std::shared_ptr<RenderContent> source,
    const ProjectionMatrix &matrix,
    const RenderContext &context,
    ProjectionBackend &backend
) {
    const AttributionScope attribution(recorder_, RenderPassReason::projection, layer.get());
    if (source && source->encoding.kind == RenderContentKind::Field) {
        // Distance fields under projective transforms are not drawn.
        if (shouldReportLayerDiagnostic(layer, LayerDiagnosticUnsupportedProjection)) {
            IPR_REPORT_ERROR("Renderer", static_cast<const void *>(layer.get()), " projects a distance field, which is not drawn");
        }
        return {renderStateEntry(layer, RenderState::Failed, source->encoding)};
    }
    if (!source || !source->surface || source->state != RenderState::Ready) {
        reportOnceForLayer(layer, LayerDiagnosticProjectionInput, "has no sampleable projection input");
        return {renderStateEntry(layer, RenderState::Failed, source ? source->encoding : colorEncoding())};
    }
    // Projection adjusts UVs when generating mipmaps; do not mutate a shared producer result.
    source = std::make_shared<RenderContent>(*source);
    const double scale = context.renderScale;
    const Rect box = visibleRect(source->frame, matrix, clipBounds(context));
    if (isNullRect(box) || isEmptyRect(box)) {
        return {};
    }
    const RasterRect raster = rasterRectForRect(box, scale, maximumTextureDimension_);
    const double x = raster.pixelMinX;
    const double y = raster.pixelMinY;
    const double w = raster.pixelWidth;
    const double h = raster.pixelHeight;
    if (!raster.valid) {
        return {renderStateEntry(layer, RenderState::Failed, source->encoding)};
    }
    const ContentEncoding encoding = source->encoding;
    clearLayerDiagnostic(layer, LayerDiagnosticUnsupportedProjection);
    const bool drawable = backend.canDrawProjection(context);
    const SurfaceRef target = backend.acquireSurface((size_t)w, (size_t)h, context);
    if (!target || !drawable) {
        return {renderStateEntry(layer, RenderState::Failed, encoding)};
    }

    SurfaceRef projectionMip;
    auto inverse = fusedMultiply(fusedInverse(matrix), translation(x / scale, y / scale));
    for (size_t index = 0; index < 6; ++index) {
        inverse[index] /= scale;
    }
    // Isolate the initialized region before generating mips: never filter across atlas slots or
    // pool padding. An affine mapping that minifies on neither axis samples level 0 whichever
    // sampler is bound (its LOD is at most 0), so it reads the source directly. Only a trilinear
    // minification filter takes the mip chain; a linear or nearest one samples the raster directly.
    if (!source->mipmapped && layer->minificationFilter() == ContentFilter::Trilinear && projectionMinifies(inverse, *source)) {
        const Rect sample = source->sampleRect;
        const auto &described = source->surface->description();
        const size_t sw = (size_t)std::round(sample.size.width * described.allocatedWidth);
        const size_t sh = (size_t)std::round(sample.size.height * described.allocatedHeight);
        if (sw == 0 || sh == 0 || sw > described.allocatedWidth || sh > described.allocatedHeight) {
            reportOnceForLayer(layer, LayerDiagnosticProjectionInput, "has an invalid projection sample extent");
            return {renderStateEntry(layer, RenderState::Failed, encoding)};
        }
        const SurfaceRef mip = backend.acquireMipmappedSurface(sw, sh, source->surface, context);
        if (!mip) {
            return {renderStateEntry(layer, RenderState::Failed, encoding)};
        }
        projectionMip = mip;
        const uint32_t originX = (uint32_t)(size_t)std::round(sample.origin.x * described.allocatedWidth);
        const uint32_t originY = (uint32_t)(size_t)std::round(sample.origin.y * described.allocatedHeight);
        std::vector<BlitStep> steps;
        steps.push_back(BlitStep::copy(source->surface, originX, originY, (uint32_t)sw, (uint32_t)sh, mip, 0, 0));
        steps.push_back(BlitStep::generateMipmaps(mip));
        backend.encodeMipmapChain(std::move(steps), sw, sh, mip, context);
        const Rect uv = source->atlasRect;
        source->atlasRect = {(uv.origin.x - sample.origin.x) / sample.size.width, (uv.origin.y - sample.origin.y) / sample.size.height,
            uv.size.width / sample.size.width, uv.size.height / sample.size.height};
        source->sampleRect = {0, 0, 1, 1};
        source->surface = mip;
        source->mipmapped = true;
    }
    clearLayerDiagnostic(layer, LayerDiagnosticProjectionInput);
    // The mip chain is read by this pass only; return it once the pass is encoded.
    struct ReleaseMip {
        ProjectionBackend &backend;
        const SurfaceRef &mip;
        const RenderContext &context;
        ~ReleaseMip() {
            if (mip) {
                backend.releaseSurface(mip, context);
            }
        }
    } releaseMip{backend, projectionMip, context};
    const auto row = [&](size_t index) {
        return std::array<float, 4>{(float)inverse[index], (float)inverse[3 + index], (float)inverse[6 + index], 0};
    };
    const Rect clip = context.clipRect ? Rect{context.clipRect->origin.x * scale - x, context.clipRect->origin.y * scale - y,
        context.clipRect->size.width * scale, context.clipRect->size.height * scale} : Rect{0, 0, w, h};
    ProjectionDraw draw;
    draw.inverse = {row(0), row(1), row(2)};
    for (const auto &values : draw.inverse) {
        for (size_t index = 0; index < 3; ++index) {
            if (!std::isfinite(values[index])) {
                return {renderStateEntry(layer, RenderState::Failed, encoding)};
            }
        }
    }
    draw.sourceFrame = edges(source->frame);
    draw.atlasRect = edges(source->atlasRect);
    draw.sampleRect = edges(source->sampleRect);
    draw.clipRect = edges(clip);
    draw.drawableSize = {(float)w, (float)h};
    draw.source = source;
    draw.minificationFilter = layer->minificationFilter();
    draw.magnificationFilter = layer->magnificationFilter();
    draw.pixels = (uint64_t)w * (uint64_t)h;
    backend.drawProjection(target, draw, context);
    auto result = std::make_shared<RenderContent>();
    result->layer = layer;
    result->surface = target;
    result->pooled = true;
    result->frame = {x / scale, y / scale, w / scale, h / scale};
    result->atlasRect = result->sampleRect = {0, 0, w / (double)target->description().allocatedWidth, h / (double)target->description().allocatedHeight};
    result->opacity = source->opacity;
    result->tint = source->tint;
    result->compositingMode = layer->compositingMode();
    result->encoding = encoding;
    result->state = RenderState::Ready;
    return {result};
}

std::shared_ptr<RenderContent> FrameBuilder::drawDeferredProjection(const DeferredGroup &group, const CaptureTarget *capture, ProjectionBackend &backend) {
    const auto layer = group.layer.lock();
    if (!layer) {
        return nullptr;
    }
    const AttributionScope attribution(recorder_, RenderPassReason::projection, layer.get());
    RenderContext local = group.context;
    const auto matrix = fusedMultiply(translation(group.rasterRect.origin.x, group.rasterRect.origin.y), *group.projection);
    CaptureTarget mappedCapture;
    bool hasCapture = false;
    if (capture) {
        auto background = std::make_shared<RenderContent>();
        background->surface = capture->surface;
        // The capture's pixels: the whole target, or a backdrop group's capture surface's rect.
        const Rect held = capture->groupSurface
            ? Rect{(double)capture->surfaceRect.minX, (double)capture->surfaceRect.minY,
                  (double)(capture->surfaceRect.maxX - capture->surfaceRect.minX), (double)(capture->surfaceRect.maxY - capture->surfaceRect.minY)}
            : Rect{0, 0, capture->pixelSize.width, capture->pixelSize.height};
        const Rect standardHeld = standardized(held);
        background->frame = {rectMinX(held) / local.renderScale - capture->offset.x, rectMinY(held) / local.renderScale - capture->offset.y,
            standardHeld.size.width / local.renderScale, standardHeld.size.height / local.renderScale};
        const auto &captured = capture->surface->description();
        background->atlasRect = background->sampleRect = {0, 0,
            standardHeld.size.width / (double)captured.allocatedWidth, standardHeld.size.height / (double)captured.allocatedHeight};
        background->opacity = 1;
        Rect captureBounds = projectionCaptureBounds(group.children);
        if (!isNullRect(captureBounds) && !isEmptyRect(captureBounds)) {
            const double pixel = 1 / local.renderScale;
            captureBounds = insetRect(captureBounds, -pixel, -pixel);
        }
        setClipBounds(local, captureBounds);
        FrameMetrics *metrics = backend.frameMetrics();
        const size_t firstPass = metrics ? metrics->passes.size() : 0;
        const auto mapped = projectContent(layer, background, fusedInverse(matrix), local, backend);
        if (metrics && metrics->recordsPasses) {
            backend.traceCaptureMap(group, *capture, firstPass, captureBounds,
                mapped.empty() ? nullptr : mapped.front(), local.renderScale);
        }
        if (!mapped.empty() && mapped.front()->state == RenderState::Failed) {
            return mapped.front();
        }
        if (!mapped.empty()) {
            const auto &entry = mapped.front();
            mappedCapture = {entry->surface,
                Size{entry->frame.size.width * local.renderScale, entry->frame.size.height * local.renderScale},
                Point{-entry->frame.origin.x, -entry->frame.origin.y}};
            hasCapture = true;
        }
    }
    setClipBounds(local, rectForProjectionBounds(group.clipRect));
    ContentList result;
    if (group.meshToList) {
        // A meshed backdrop's group: its children drawn in the layer's space over the mapped capture, then the
        // group through its mesh and the layer's transform.
        result = renderMeshedLayer(
            group.context.instance, group.children, local, *group.meshToList, hasCapture ? &mappedCapture : nullptr, backend
        );
    } else {
        result = projectContents(layer, group.children, matrix, local, hasCapture ? &mappedCapture : nullptr, backend);
    }
    if (hasCapture) {
        // Read only by the replay above.
        backend.releaseSurface(mappedCapture.surface, local);
    }
    return result.empty() ? nullptr : result.front();
}

} // namespace ipr::rendering
