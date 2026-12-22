//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/CompositeDraw.h"
#include "Rendering/MeshDraw.h"
#include "Rendering/RectGeometry.h"
#include "Scene/MeshTransform.h"
#include <algorithm>
#include <cmath>


namespace ipr::rendering {

namespace {

/// Rounds a clip rectangle to target pixels relative to `origin` using `floor(0.5 + edge)`.
std::array<double, 4> roundedPixelRect(const Rect &rect, double scale, double originX, double originY) {
    const Rect standard = standardized(rect);
    return {
        std::floor(0.5 + standard.origin.x * scale) - originX,
        std::floor(0.5 + standard.origin.y * scale) - originY,
        std::floor(0.5 + (standard.origin.x + standard.size.width) * scale) - originX,
        std::floor(0.5 + (standard.origin.y + standard.size.height) * scale) - originY,
    };
}

/// Whether `matrix` maps the plane z = 0 onto the target with axis-aligned edges and no perspective.
bool rectilinearOnPlane(const MeshMatrix &matrix) {
    return matrix[3] == 0 && matrix[7] == 0 && matrix[15] != 0 && matrix[1] == 0 && matrix[4] == 0;
}

/// The volume of `rect` at depth zero.
Volume flatVolume(const Rect &rect) {
    const Rect standard = standardized(rect);
    return {
        {standard.origin.x, standard.origin.y, 0},
        {standard.origin.x + standard.size.width, standard.origin.y + standard.size.height, 0},
    };
}

} // namespace

MeshMatrix FrameBuilder::meshLayerToTarget(size_t node, const ContextMapping &mapping) const {
    const Point anchor = scene_.anchor(node);
    return concatMeshMatrices(
        layerToSuperlayer(scene_.geometryTransform(node), anchor, anchor),
        concatMeshMatrices(
            concatMeshMatrices(meshTranslation(mapping.origin.x, mapping.origin.y, 0), meshScale(mapping.scaleX, mapping.scaleY, 1)),
            meshTranslation(mapping.offset.x, mapping.offset.y, 0)
        )
    );
}

Rect FrameBuilder::backdropMeshFrame(size_t node, const Rect &boundingBox, const ContextMapping &mapping) const {
    const auto &layer = *scene_.layers()[node];
    const MeshMatrix toTarget = meshLayerToTarget(node, mapping);
    Rect frame = nullRect();
    if (isNullRect(boundingBox)) {
        return frame;
    }
    const auto add = [&](const ProjectionBounds &bounds) {
        if (bounds.kind == ProjectionBoundsKind::Finite) {
            frame = unionRects(frame, bounds.rect);
        }
    };
    if (const auto mesh = drawnMeshTransform(layer)) {
        add(meshedLayerFrame(*mesh, layer.bounds(), layer.clipToBounds(), {ProjectionBoundsKind::Finite, boundingBox}, toTarget));
    }
    add(meshVolumeBounds(flatVolume(boundingBox), toTarget));
    return frame;
}

std::shared_ptr<RenderContent> FrameBuilder::drawBackdropMesh(
    const DeferredGroup &group,
    const CaptureTarget &capture,
    const BackdropBuffer &buffer,
    DrawListBackend &backend
) {
    const std::shared_ptr<Layer> layer = group.layer.lock();
    const auto mesh = layer ? drawnMeshTransform(*layer) : nullptr;
    if (!mesh || !group.meshToList || !buffer.output) {
        return nullptr;
    }
    const AttributionScope attribution(recorder_, RenderPassReason::mesh, layer.get());
    const RenderContext &context = backend.context();
    const double scale = context.renderScale;
    // The target: the group's raster, whose edges lie on the list's pixels.
    const Rect &raster = group.rasterRect;
    const double x = std::round(rectMinX(raster) * scale);
    const double y = std::round(rectMinY(raster) * scale);
    const double w = std::round(rectMaxX(raster) * scale) - x;
    const double h = std::round(rectMaxY(raster) * scale) - y;
    if (!(w >= 1) || !(h >= 1)) {
        return nullptr;
    }
    const MeshMatrix &layerToList = *group.meshToList;
    const Rect &bounds = layer->bounds();
    // Map `to` mesh vertices through the layer-to-list transform into raster-relative target pixels.
    const MeshMatrix toTargetPixels =
        concatMeshMatrices(concatMeshMatrices(layerToList, meshScale(scale, scale, 1)), meshTranslation(-x, -y, 0));
    // Map the layer's bounds through its transform into the capture's device pixels, then scale to
    // output texel coordinates relative to the output rect's origin.
    const MeshMatrix layerToDevice = concatMeshMatrices(
        concatMeshMatrices(layerToList, meshTranslation(capture.offset.x, capture.offset.y, 0)),
        meshScale(scale, scale, 1)
    );
    const auto &output = buffer.output->description();
    const double allocatedWidth = (double)output.allocatedWidth;
    const double allocatedHeight = (double)output.allocatedHeight;
    const auto &rect = buffer.outputRect;
    const MeshTextureMapping texture = meshTextureMappingFromRect(
        bounds,
        layerToDevice,
        buffer.outputScale,
        {(double)rect.x, (double)rect.y},
        {allocatedWidth, allocatedHeight}
    );
    auto geometry = meshDrawGeometry(*mesh, bounds, toTargetPixels, meshClipSpace(w, h), texture);
    if (!geometry || geometry->vertices.empty()) {
        return nullptr;
    }
    MeshDraw draw;
    draw.geometry = std::move(*geometry);
    // Clamp texture sampling to texel centers along the output rectangle edges for edge-replicating meshes.
    draw.textureClamp = {
        static_cast<float>(0.5 / allocatedWidth),
        static_cast<float>(0.5 / allocatedHeight),
        static_cast<float>((static_cast<double>(rect.width) - 0.5) / allocatedWidth),
        static_cast<float>((static_cast<double>(rect.height) - 0.5) / allocatedHeight)
    };
    // The pixels drawn: the raster (the list's clip crops the composite), within the layer's bounds through
    // its rectilinear transform when it clips to them.
    std::array<double, 4> scissor{0, 0, w, h};
    if (layer->clipToBounds()) {
        const ProjectionBounds clipped = meshVolumeBounds(flatVolume(bounds), layerToList);
        if (clipped.kind == ProjectionBoundsKind::Finite) {
            const auto edges = roundedPixelRect(clipped.rect, scale, x, y);
            scissor = {std::max(scissor[0], edges[0]), std::max(scissor[1], edges[1]), std::min(scissor[2], edges[2]),
                std::min(scissor[3], edges[3])};
        } else if (clipped.kind == ProjectionBoundsKind::Empty) {
            return nullptr;
        }
    }
    if (!(scissor[2] > scissor[0]) || !(scissor[3] > scissor[1])) {
        return nullptr;
    }
    draw.scissor = {(float)scissor[0], (float)scissor[1], (float)scissor[2], (float)scissor[3]};
    draw.drawableSize = {(float)w, (float)h};
    auto source = std::make_shared<RenderContent>();
    source->layer = layer;
    source->surface = buffer.output;
    source->frame = {0, 0, (double)rect.width, (double)rect.height};
    source->atlasRect = source->sampleRect = {0, 0, rect.width / allocatedWidth, rect.height / allocatedHeight};
    source->opacity = 1;
    source->encoding = colorEncoding();
    source->state = RenderState::Ready;
    draw.source = source;
    draw.minificationFilter = layer->minificationFilter();
    draw.magnificationFilter = layer->magnificationFilter();
    draw.pixels = (uint64_t)w * (uint64_t)h;
    const auto projection = backend.projection();
    const SurfaceRef target = projection->canDrawMesh(context) ? projection->acquireSurface((size_t)w, (size_t)h, context) : nullptr;
    if (!target) {
        return renderStateEntry(layer, RenderState::Failed, colorEncoding());
    }
    projection->drawMesh(target, draw, context);
    auto result = std::make_shared<RenderContent>();
    result->layer = layer;
    result->surface = target;
    result->pooled = true;
    result->frame = {x / scale - rectMinX(raster), y / scale - rectMinY(raster), w / scale, h / scale};
    result->atlasRect = result->sampleRect = {0, 0, w / (double)target->description().allocatedWidth,
        h / (double)target->description().allocatedHeight};
    result->opacity = 1;
    result->encoding = colorEncoding();
    result->state = RenderState::Ready;
    return result;
}

ContentList FrameBuilder::renderMeshedLayer(
    size_t node,
    ContentList contents,
    const RenderContext &context,
    const MeshMatrix &layerToTarget,
    const CaptureTarget *capture,
    ProjectionBackend &backend
) {
    const auto &layer = scene_.layers()[node];
    const AttributionScope attribution(recorder_, RenderPassReason::mesh, layer.get());
    const auto mesh = drawnMeshTransform(*layer);
    if (!mesh) {
        return {};
    }
    for (const auto &entry : contents) {
        if (entry->state == RenderState::Failed) {
            return {entry};
        }
    }
    if (contents.size() == 1 && contents.front()->state == RenderState::Empty) {
        return contents;
    }
    contents.erase(std::remove_if(contents.begin(), contents.end(), [](const std::shared_ptr<RenderContent> &content) {
        return content->state == RenderState::Empty;
    }), contents.end());
    if (contents.empty()) {
        return {};
    }
    for (const auto &entry : contents) {
        if (entry->encoding.kind == RenderContentKind::Field) {
            // Distance fields drawn through a mesh transform are not supported.
            reportOnceForLayer(layer, LayerDiagnosticUnsupportedProjection, "draws a distance field through a mesh, which is not built");
            return {renderStateEntry(layer, RenderState::Failed, entry->encoding)};
        }
    }
    const double scale = context.renderScale;
    RenderContext local = context;
    local.mapping = {};
    local.clipRect.reset();
    local.targetBounds.reset();

    // The mask combines after the mesh and the layer's transform, outside the mesh: the mask node draws the
    // mask layer through the masked layer's transform only.
    auto split = splitLayerMask(contents, layer.get());

    // The group: the subtree's one raster (the offscreen route a mesh gives the layer), else its entries drawn
    // into a raster with the apron the mesh reads.
    std::shared_ptr<RenderContent> source = contents.front();
    bool producedSource = false;
    const bool plainRaster = contents.size() == 1 && source->surface && !source->solidColor && !source->deferredGroup &&
                             !source->referencedOutput && !source->gradientDraw && !source->maskDraw && source->roundedClips.empty() &&
                             !hasEdgeCoverage(source->edgeCoverage) && source->state == RenderState::Ready;
    if (!plainRaster) {
        Rect box = nullRect();
        for (const auto &content : contents) {
            box = unionRects(box, content->frame);
        }
        if (isNullRect(box) || isEmptyRect(box)) {
            return {};
        }
        if (!mesh->replicatesEdges()) {
            box = insetRect(box, -1 / scale, -1 / scale);
        }
        const RasterRect raster = rasterRectForRect(box, scale, maximumTextureDimension_);
        if (!raster.valid) {
            return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
        }
        const SurfaceRef surface = backend.acquireSurface((size_t)raster.pixelWidth, (size_t)raster.pixelHeight, local);
        if (!surface) {
            return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
        }
        for (auto &content : contents) {
            content = offsetEntry(content, -raster.pixelMinX / scale, -raster.pixelMinY / scale);
        }
        CaptureTarget inner;
        if (capture) {
            inner = *capture;
            inner.offset = Point{capture->offset.x + raster.pixelMinX / scale, capture->offset.y + raster.pixelMinY / scale};
        }
        backend.drawList(contents, surface, capture ? &inner : nullptr, local);
        if (split) {
            takeDeferredGroupMask(*split, {raster.pixelMinX / scale, raster.pixelMinY / scale});
        }
        source = std::make_shared<RenderContent>();
        source->surface = surface;
        source->pooled = true;
        source->frame = pointRect(raster, scale);
        source->atlasRect = source->sampleRect = {0, 0, raster.pixelWidth / (double)surface->description().allocatedWidth,
            raster.pixelHeight / (double)surface->description().allocatedHeight};
        source->opacity = 1;
        source->encoding = colorEncoding();
        source->state = RenderState::Ready;
        producedSource = true;
    }
    struct ReleaseSource {
        FrameBuilder &builder;
        ProjectionBackend &backend;
        const std::shared_ptr<RenderContent> &source;
        const RenderContext &context;
        bool produced;
        ~ReleaseSource() {
            // The mesh draw is the last read of a raster produced here or for the group.
            if (source && (produced || builder.releasesConsumedSurface(*source))) {
                backend.releaseSurface(source->surface, context);
            }
        }
    } releaseSource{*this, backend, source, context, producedSource};

    const Rect &bounds = layer->bounds();
    const Rect clip = context.clipRect ? *context.clipRect : infiniteRect();
    ProjectionBounds frame = meshedLayerFrame(
        *mesh,
        bounds,
        layer->clipToBounds(),
        {ProjectionBoundsKind::Finite, source->frame},
        layerToTarget
    );
    if (frame.kind == ProjectionBoundsKind::Empty) {
        return {};
    }
    Rect box = frame.kind == ProjectionBoundsKind::Unbounded ? clip : frame.rect;
    if (!isInfiniteRect(clip)) {
        box = intersectRects(box, clip);
    }
    if (isNullRect(box) || isEmptyRect(box) || isInfiniteRect(box)) {
        return {};
    }
    const RasterRect raster = rasterRectForRect(box, scale, maximumTextureDimension_);
    if (!raster.valid) {
        return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
    }
    const double x = raster.pixelMinX;
    const double y = raster.pixelMinY;
    const double w = raster.pixelWidth;
    const double h = raster.pixelHeight;

    // The source's texture coordinates of the layer's points: `from` × the vertex scale + the vertex
    // translation, a point of the layer, mapped into the source's normalized coordinates.
    const MeshTransform::VertexTransform vertexTransform = mesh->vertexTransform(bounds);
    const auto &described = source->surface->description();
    const double allocatedWidth = (double)described.allocatedWidth;
    const double allocatedHeight = (double)described.allocatedHeight;
    const Rect frameRect = standardized(source->frame);
    if (!(frameRect.size.width > 0) || !(frameRect.size.height > 0)) {
        return {};
    }
    const double uvPerPointX = source->atlasRect.size.width / frameRect.size.width;
    const double uvPerPointY = source->atlasRect.size.height / frameRect.size.height;
    MeshTextureMapping texture;
    texture.scale = {(float)(vertexTransform.scale[0] * uvPerPointX), (float)(vertexTransform.scale[1] * uvPerPointY)};
    texture.offset = {(float)((vertexTransform.translation[0] - frameRect.origin.x) * uvPerPointX + source->atlasRect.origin.x),
        (float)((vertexTransform.translation[1] - frameRect.origin.y) * uvPerPointY + source->atlasRect.origin.y)};

    MeshMatrix toTargetPixels = concatMeshMatrices(layerToTarget, meshScale(scale, scale, 1));
    toTargetPixels = concatMeshMatrices(toTargetPixels, meshTranslation(-x, -y, 0));
    auto geometry = meshDrawGeometry(*mesh, bounds, toTargetPixels, meshClipSpace(w, h), texture);
    if (!geometry || geometry->vertices.empty()) {
        return {};
    }

    MeshDraw draw;
    draw.geometry = std::move(*geometry);
    double texelMinX = source->sampleRect.origin.x * allocatedWidth;
    double texelMinY = source->sampleRect.origin.y * allocatedHeight;
    double texelMaxX = (source->sampleRect.origin.x + source->sampleRect.size.width) * allocatedWidth;
    double texelMaxY = (source->sampleRect.origin.y + source->sampleRect.size.height) * allocatedHeight;
    if (mesh->replicatesEdges()) {
        const Rect from = standardized(mesh->bounds(bounds));
        const double texelsPerPointX = uvPerPointX * allocatedWidth;
        const double texelsPerPointY = uvPerPointY * allocatedHeight;
        const double originX = source->atlasRect.origin.x * allocatedWidth;
        const double originY = source->atlasRect.origin.y * allocatedHeight;
        // Round the source region of interest outward to whole group pixels.
        texelMinX = std::max(texelMinX, std::floor((from.origin.x - frameRect.origin.x) * texelsPerPointX + originX));
        texelMinY = std::max(texelMinY, std::floor((from.origin.y - frameRect.origin.y) * texelsPerPointY + originY));
        texelMaxX = std::min(texelMaxX,
            std::ceil((from.origin.x + from.size.width - frameRect.origin.x) * texelsPerPointX + originX));
        texelMaxY = std::min(texelMaxY,
            std::ceil((from.origin.y + from.size.height - frameRect.origin.y) * texelsPerPointY + originY));
    }
    if (!(texelMaxX > texelMinX) || !(texelMaxY > texelMinY)) {
        return {};
    }
    draw.textureClamp = {(float)((texelMinX + 0.5) / allocatedWidth), (float)((texelMinY + 0.5) / allocatedHeight),
        (float)((texelMaxX - 0.5) / allocatedWidth), (float)((texelMaxY - 0.5) / allocatedHeight)};

    std::array<double, 4> scissor{0, 0, w, h};
    const auto intersectScissor = [&](const std::array<double, 4> &rect) {
        scissor = {std::max(scissor[0], rect[0]), std::max(scissor[1], rect[1]), std::min(scissor[2], rect[2]), std::min(scissor[3], rect[3])};
    };
    if (!isInfiniteRect(clip)) {
        intersectScissor(roundedPixelRect(clip, scale, x, y));
    }
    if (layer->clipToBounds()) {
        if (rectilinearOnPlane(layerToTarget)) {
            const auto &m = layerToTarget;
            const double x0 = (m[0] * bounds.origin.x + m[12]) / m[15];
            const double x1 = (m[0] * (bounds.origin.x + bounds.size.width) + m[12]) / m[15];
            const double y0 = (m[5] * bounds.origin.y + m[13]) / m[15];
            const double y1 = (m[5] * (bounds.origin.y + bounds.size.height) + m[13]) / m[15];
            intersectScissor(roundedPixelRect({std::min(x0, x1), std::min(y0, y1), std::fabs(x1 - x0), std::fabs(y1 - y0)}, scale, x, y));
        } else {
            // The bounds' corners in the target's pixels; the planes keep the side the next corner is on.
            std::array<std::array<double, 2>, 4> corners;
            bool behind = false;
            const double points[4][2] = {
                {bounds.origin.x, bounds.origin.y},
                {bounds.origin.x + bounds.size.width, bounds.origin.y},
                {bounds.origin.x + bounds.size.width, bounds.origin.y + bounds.size.height},
                {bounds.origin.x, bounds.origin.y + bounds.size.height},
            };
            for (size_t index = 0; index < 4; ++index) {
                const auto &m = toTargetPixels;
                const double px = points[index][0];
                const double py = points[index][1];
                const double cw = m[3] * px + m[7] * py + m[15];
                if (!(cw > 1e-6)) {
                    behind = true;
                    break;
                }
                corners[index] = {(m[0] * px + m[4] * py + m[12]) / cw, (m[1] * px + m[5] * py + m[13]) / cw};
            }
            if (!behind) {
                for (size_t index = 0; index < 4; ++index) {
                    const auto &a = corners[index];
                    const auto &b = corners[(index + 1) % 4];
                    const auto &next = corners[(index + 2) % 4];
                    double na = a[1] - b[1];
                    double nb = b[0] - a[0];
                    double c = -(na * a[0] + nb * a[1]);
                    if (na * next[0] + nb * next[1] + c < 0) {
                        na = -na;
                        nb = -nb;
                        c = -c;
                    }
                    if (na == 0 && nb == 0) {
                        continue;
                    }
                    draw.clipPlanes[draw.clipPlaneCount++] = {(float)na, (float)nb, (float)c};
                }
            }
        }
    }
    scissor = {std::max(0.0, scissor[0]), std::max(0.0, scissor[1]), std::min(w, scissor[2]), std::min(h, scissor[3])};
    if (!(scissor[2] > scissor[0]) || !(scissor[3] > scissor[1])) {
        return {};
    }
    draw.scissor = {(float)scissor[0], (float)scissor[1], (float)scissor[2], (float)scissor[3]};
    draw.drawableSize = {(float)w, (float)h};
    draw.source = source;
    draw.minificationFilter = layer->minificationFilter();
    draw.magnificationFilter = layer->magnificationFilter();
    draw.pixels = (uint64_t)w * (uint64_t)h;
    const bool drawable = backend.canDrawMesh(context);
    const SurfaceRef target = drawable ? backend.acquireSurface((size_t)w, (size_t)h, context) : nullptr;
    if (!target) {
        return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
    }
    backend.drawMesh(target, draw, context);
    auto result = std::make_shared<RenderContent>();
    result->layer = layer;
    result->surface = target;
    result->pooled = true;
    result->frame = pointRect(raster, scale);
    result->atlasRect = result->sampleRect = {0, 0, w / (double)target->description().allocatedWidth, h / (double)target->description().allocatedHeight};
    result->opacity = source->opacity;
    result->tint = source->tint;
    result->compositingMode = layer->compositingMode();
    result->encoding = colorEncoding();
    result->state = RenderState::Ready;
    if (!split) {
        return {result};
    }
    // The layer's transform without the mesh, flattened onto the target's plane (z dropped).
    const auto &m = layerToTarget;
    const ProjectionMatrix layerMatrix = {m[0], m[1], m[3], m[4], m[5], m[7], m[12], m[13], m[15]};
    return combineSplitLayerMask({result}, *split, [&](const std::shared_ptr<RenderContent> &mask) {
        return projectContent(layer, mask, layerMatrix, context, backend);
    }, backend, context);
}

} // namespace ipr::rendering
