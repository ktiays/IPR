//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/ContentRegion.h"
#include "Rendering/LayerGeometry.h"
#include "Rendering/MeshDraw.h"
#include "Rendering/RectGeometry.h"
#include "Rendering/TransformClass.h"
#include "Scene/BackdropLayer.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/MeshTransform.h"
#include "Scene/SDFLayer.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace ipr::rendering {

// MARK: - Offscreen surfaces

bool groupDrawsChildren(const DeferredGroup &group) {
    return std::any_of(group.children.begin(), group.children.end(), [](const auto &child) {
        return child->deferredGroup ||
            (child->compositesInParent && child->state == RenderState::Ready && child->encoding.kind == RenderContentKind::Color);
    });
}

namespace {

/// Translates `bounds` by `(dx, dy)`.
ProjectionBounds offsetBounds(const ProjectionBounds &bounds, double dx, double dy) {
    return projectionBoundsForRect(offsetRect(rectForProjectionBounds(bounds), dx, dy));
}

} // namespace

std::shared_ptr<RenderContent> offsetEntry(const std::shared_ptr<RenderContent> &entry, double dx, double dy) {
    auto moved = std::make_shared<RenderContent>(*entry);
    moved->frame.origin.x += dx;
    moved->frame.origin.y += dy;
    if (moved->transparentSourceClip) {
        moved->transparentSourceClip->origin.x += dx;
        moved->transparentSourceClip->origin.y += dy;
    }
    if (!moved->deferredGroup) {
        return moved;
    }
    moved->deferredGroup = std::make_shared<DeferredGroup>(*moved->deferredGroup);
    auto &group = *moved->deferredGroup;
    group.rasterRect = offsetRect(group.rasterRect, dx, dy);
    group.clipRect = offsetBounds(group.clipRect, dx, dy);
    group.layerMapping.offset.x += dx;
    group.layerMapping.offset.y += dy;
    if (group.meshToList) {
        group.meshToList = concatMeshMatrices(*group.meshToList, meshTranslation(dx, dy, 0));
    }
    if (group.masksCorners) {
        group.cornerClip.center.x += dx;
        group.cornerClip.center.y += dy;
        for (auto &region : group.cornerRegions) {
            region.origin.x += dx;
            region.origin.y += dy;
        }
        if (group.cornerMask) {
            group.cornerMask->transform.tx += dx;
            group.cornerMask->transform.ty += dy;
        }
        for (auto &child : group.children) {
            child = offsetEntry(child, dx, dy);
        }
        for (auto &child : group.roundedChildren) {
            child = offsetEntry(child, dx, dy);
        }
    }
    return moved;
}

RasterRect alignedToEvenPixels(RasterRect raster) {
    const double alignedX = 2 * std::floor(raster.pixelMinX / 2);
    const double alignedY = 2 * std::floor(raster.pixelMinY / 2);
    raster.pixelWidth += raster.pixelMinX - alignedX;
    raster.pixelHeight += raster.pixelMinY - alignedY;
    raster.cropX -= raster.pixelMinX - alignedX;
    raster.cropY -= raster.pixelMinY - alignedY;
    raster.pixelMinX = alignedX;
    raster.pixelMinY = alignedY;
    return raster;
}

std::shared_ptr<RenderContent> entryCompositing(
    const std::shared_ptr<RenderContent> &result,
    const std::shared_ptr<Layer> &layer,
    const std::optional<Rect> &rasterRect,
    const std::optional<Rect> &clip,
    double opacity,
    std::array<float, 3> tint,
    const ContextMapping &rasterMapping,
    const std::optional<Rect> &drawnExtent
) {
    const Rect rasterOrigin = rasterRect ? *rasterRect : infiniteRect();
    Rect frame = offsetRect(result->frame, rasterOrigin.origin.x, rasterOrigin.origin.y);
    Rect atlasRect = result->atlasRect;
    if (!cropRenderContent(frame, atlasRect, rasterRect)) {
        return nullptr;
    }
    if (!(rasterMapping == ContextMapping{})) {
        if (result->encoding.kind == RenderContentKind::Color && !cropRenderContent(frame, atlasRect, drawnExtent)) {
            return nullptr;
        }
        frame = rasterMapping.apply(frame);
    }
    if (!cropRenderContent(frame, atlasRect, clip)) {
        return nullptr;
    }
    auto entry = std::make_shared<RenderContent>();
    entry->layer = layer;
    entry->surface = result->surface;
    entry->pooled = result->pooled;
    entry->sdfElement = result->sdfElement;
    entry->sdfEffect = result->sdfEffect;
    entry->sdfEffectDraw = result->sdfEffectDraw;
    entry->frame = frame;
    entry->opacity = result->encoding.kind == RenderContentKind::Field ? 1 : opacity;
    if (result->encoding.kind != RenderContentKind::Field) {
        entry->tint = tint;
    }
    if (const auto &stage = result->destinationColorMatrix;
        stage && stage->colorMatrix && result->encoding.kind == RenderContentKind::Color) {
        const float alpha = static_cast<float>(opacity);
        const std::array<float, 4> color{
            static_cast<float>(tint[0] * opacity),
            static_cast<float>(tint[1] * opacity),
            static_cast<float>(tint[2] * opacity),
            alpha,
        };
        const bool opaque = result->samplesOpaqueSurface();
        auto draw = std::make_shared<ColorMatrixDraw>(emitColorMatrix(*stage->colorMatrix, stage->colorMatrixMode, color, opaque));
        entry->opacity = draw->color[3];
        entry->tint = draw->color[3] > 0
            ? std::array<float, 3>{draw->color[0] / draw->color[3], draw->color[1] / draw->color[3], draw->color[2] / draw->color[3]}
            : std::array<float, 3>{1, 1, 1};
        // The operation runs in the composite; a diagonal one (3) is the draw color alone.
        if (draw->operation != ColorOperation::Modulate) {
            entry->colorMatrixDraw = std::move(draw);
        }
    }
    entry->compositingMode = layer->compositingMode();
    entry->atlasRect = atlasRect;
    entry->sampleRect = result->sampleRect;
    entry->mipmapped = result->mipmapped;
    entry->encoding = result->encoding;
    entry->state = stateForEncoding(result->encoding);
    return entry;
}

std::optional<Rect> outputClipForLayer(const Layer &layer, const RenderContext &context) {
    return layerClipBounds(layer, context.mapping, context.clipRect);
}

// MARK: - Layer outputs

std::optional<Rect> outputLayerPixels(const Layer &layer, const RenderContent &result, const RenderContext &context) {
    if (!result.surface || result.encoding.kind != RenderContentKind::Color) {
        return std::nullopt;
    }
    const double renderScale = context.renderScale;
    const double textureWidth = result.surface->description().allocatedWidth;
    const double textureHeight = result.surface->description().allocatedHeight;
    const auto frame = standardized(result.frame);
    const auto atlas = standardized(result.atlasRect);
    const double framePixelWidth = frame.size.width * renderScale;
    const double framePixelHeight = frame.size.height * renderScale;
    const double sourcePixelWidth = atlas.size.width * textureWidth;
    const double sourcePixelHeight = atlas.size.height * textureHeight;
    const auto integral = [](double value, double magnitude) -> std::optional<double> {
        const double rounded = std::round(value);
        const double bound = 64 * std::numeric_limits<double>::epsilon() * std::max(1.0, magnitude);
        return std::abs(value - rounded) <= bound ? std::optional<double>(rounded) : std::nullopt;
    };
    // One texel per target pixel, within the same precision.
    const double scaleMagnitude = std::max({framePixelWidth, framePixelHeight, sourcePixelWidth, sourcePixelHeight});
    if (!integral(framePixelWidth - sourcePixelWidth, scaleMagnitude) || !integral(framePixelHeight - sourcePixelHeight, scaleMagnitude) ||
        std::round(framePixelWidth - sourcePixelWidth) != 0 || std::round(framePixelHeight - sourcePixelHeight) != 0) {
        return std::nullopt;
    }
    const auto bounds = context.mapping.apply(standardized(layer.bounds()));
    const auto texel = [&](double point, double frameEdge, double atlasEdge, double textureExtent) {
        return (point - frameEdge) * renderScale + atlasEdge * textureExtent;
    };
    const double minX = texel(bounds.origin.x, frame.origin.x, atlas.origin.x, textureWidth);
    const double minY = texel(bounds.origin.y, frame.origin.y, atlas.origin.y, textureHeight);
    const double maxX = texel(bounds.origin.x + bounds.size.width, frame.origin.x, atlas.origin.x, textureWidth);
    const double maxY = texel(bounds.origin.y + bounds.size.height, frame.origin.y, atlas.origin.y, textureHeight);
    const double magnitude = std::max({
        std::abs(bounds.origin.x * renderScale),
        std::abs(bounds.origin.y * renderScale),
        std::abs((bounds.origin.x + bounds.size.width) * renderScale),
        std::abs((bounds.origin.y + bounds.size.height) * renderScale),
        std::abs(frame.origin.x * renderScale),
        std::abs(frame.origin.y * renderScale),
        textureWidth,
        textureHeight,
    });
    const auto x0 = integral(minX, magnitude);
    const auto y0 = integral(minY, magnitude);
    const auto x1 = integral(maxX, magnitude);
    const auto y1 = integral(maxY, magnitude);
    if (!x0 || !y0 || !x1 || !y1 || !(*x1 > *x0) || !(*y1 > *y0)) {
        return std::nullopt;
    }
    // Inside the result's texels, which exceed them by at most the texel that rounding outward adds
    // on each side: a result holding content beyond the layer's bounds (a shadow, sublayers outside
    // them) or cropped by a clip publishes its whole region, as before.
    const double atlasMinX = std::round(atlas.origin.x * textureWidth);
    const double atlasMinY = std::round(atlas.origin.y * textureHeight);
    const double atlasMaxX = atlasMinX + std::round(sourcePixelWidth);
    const double atlasMaxY = atlasMinY + std::round(sourcePixelHeight);
    if (*x0 < atlasMinX || *y0 < atlasMinY || *x1 > atlasMaxX || *y1 > atlasMaxY || *x0 - atlasMinX > 1 ||
        *y0 - atlasMinY > 1 || atlasMaxX - *x1 > 1 || atlasMaxY - *y1 > 1) {
        return std::nullopt;
    }
    return Rect{*x0, *y0, *x1 - *x0, *y1 - *y0};
}

std::optional<Rect> outputPlacement(const Layer &layer, const RenderContent &result, const RenderContext &context) {
    if (!result.surface || result.encoding.kind != RenderContentKind::Color) {
        return std::nullopt;
    }
    const auto bounds = context.mapping.apply(standardized(layer.bounds()));
    const auto frame = standardized(result.frame);
    if (!(bounds.size.width > 0) || !(bounds.size.height > 0) || !(frame.size.width > 0) || !(frame.size.height > 0)) {
        return std::nullopt;
    }
    if (frame.origin.x == bounds.origin.x && frame.origin.y == bounds.origin.y && frame.size.width == bounds.size.width &&
        frame.size.height == bounds.size.height) {
        return std::nullopt;
    }
    const Rect placement{
        (frame.origin.x - bounds.origin.x) / bounds.size.width,
        (frame.origin.y - bounds.origin.y) / bounds.size.height,
        frame.size.width / bounds.size.width,
        frame.size.height / bounds.size.height,
    };
    if (!std::isfinite(placement.origin.x) || !std::isfinite(placement.origin.y) || !std::isfinite(placement.size.width) ||
        !std::isfinite(placement.size.height)) {
        return std::nullopt;
    }
    return placement;
}

// MARK: - The frame builder

bool FrameBuilder::rastersInLayerSpace(const RenderContext &context) const {
    if (context.mapping.isTranslation()) {
        return false;
    }
    const auto &node = scene_.composition().nodes[context.instance];
    // Backdrops and SDF effects stay on the destination pixel grid rather than rasterizing in local space.
    return !(
        node.route == RenderRoute::Backdrop || node.containsBackdrop || scene_.drawsSDFEffectInDestination(context.instance) ||
        scene_.retainsSDFEffectForOpacity(context.instance)
    );
}

RenderContext FrameBuilder::rasterSpace(const RenderContext &context) const {
    RenderContext space = context;
    if (!rastersInLayerSpace(context)) {
        return space;
    }
    space.targetMapping = context.targetMapping.concatenating(context.mapping);
    space.mapping = {};
    if (context.clipRect) {
        space.clipRect = context.mapping.inverse(*context.clipRect);
    }
    if (context.targetBounds) {
        space.targetBounds = context.mapping.inverse(*context.targetBounds);
    }
    return space;
}

ContextMapping FrameBuilder::rasterMapping(const RenderContext &context) const {
    return rastersInLayerSpace(context) ? context.mapping : ContextMapping{};
}

bool FrameBuilder::resultIsReadOnlyInPlace(size_t instance) const {
    if (scene_.composition().nodes[instance].hasConsumers) {
        return false;
    }
    for (const auto &use : scene_.outputUses()) {
        if (use.source == instance) {
            return false;
        }
    }
    return true;
}

bool FrameBuilder::windowsBackdrop(const Layer &layer, const RenderContext &context) const {
    const auto &composition = scene_.composition();
    const auto &node = composition.nodes[context.instance];
    if (node.route != RenderRoute::Backdrop || dynamic_cast<const SDFLayer *>(&layer)) {
        return false;
    }
    for (const auto child : node.children) {
        if (composition.nodes[child].live && composition.nodes[child].containsBackdrop) {
            return false;
        }
    }
    return resultIsReadOnlyInPlace(context.instance);
}

RasterRect FrameBuilder::offscreenRaster(const std::shared_ptr<Layer> &layer, const Rect &boundingBox, const RenderContext &target) const {
    RasterRect raster = [&]() -> RasterRect {
        const RenderContext context = rasterSpace(target);
        // A layer whose bounding box holds what is drawn outside its surface (an image shadow) sizes the surface
        // by its raster box (`LayerFrameBounds::rasterBox`).
        const auto &frameBounds = target.instance < layerBounds_.size() ? layerBounds_[target.instance] : LayerFrameBounds{};
        Rect box = context.mapping.apply(frameBounds.rasterBox ? *frameBounds.rasterBox : boundingBox);
        const auto &node = scene_.composition().nodes[context.instance];
        // A lone backdrop drawn through its mesh covers its mesh's frame through its own transform, which
        // its context's mapping leaves out.
        if (scene_.nodes()[context.instance].drawsBackdropMesh) {
            box = backdropMeshFrame(context.instance, boundingBox, context.mapping);
        }
        if (node.meshed) {
            // A mesh reads its group with a one-pixel apron: the mesh's
            // bilinear reads at the group's edge take transparent texels, never the pool's.
            if (const auto mesh = drawnMeshTransform(*layer); mesh && !mesh->replicatesEdges() && !isNullRect(box)) {
                const double pixel = 1 / context.renderScale;
                box = insetRect(box, -pixel, -pixel);
            }
        }
        // Only a group whose result is drawn in this target and nowhere else holds a window: a source
        // or an output is read beyond what this target shows, a field is sampled beyond it by its
        // effects, and a backdrop inside a color group reads the group around itself.
        const auto visible = context.visibleBounds();
        const bool colorGroup =
            node.route == RenderRoute::Offscreen && !node.containsBackdrop && resultIsReadOnlyInPlace(context.instance);
        const bool backdrop = windowsBackdrop(*layer, context);
        if (const auto *field = dynamic_cast<const SDFLayer *>(layer.get()); field && visible && !(field->gaussianRadius() > 0)) {
            double reach = chainRegionOfInterestOutset(*layer, 1 / context.renderScale);
            if (const auto uses = filterBindings_.uses().find(layer); uses != filterBindings_.uses().end()) {
                for (const auto &use : uses->second) {
                    reach = std::max(reach, chainReach(*use.consumer));
                }
            }
            const RasterRect whole = rasterRectForRect(box, context.renderScale, std::numeric_limits<double>::infinity());
            return windowedRasterRect(whole, *visible, reach, context.renderScale, maximumTextureDimension_, RasterWindow::exact);
        }
        if (!(colorGroup || backdrop) || !visible) {
            return rasterRectForRect(box, context.renderScale, maximumTextureDimension_);
        }
        // The whole rect without the device limit (which takes an integer): only the window must fit it.
        const RasterRect whole = rasterRectForRect(box, context.renderScale, std::numeric_limits<double>::infinity());
        if (!backdrop) {
            // The chain's input is requested over what the target shows grown by each filter's region
            // of interest, from the last filter to the first.
            // Only raster-cache-eligible groups keep the oversized content window so scrolling reuses
            // the cached texture; uncacheable groups are drawn for this frame alone.
            const bool cacheEligible = rasterCacheEnabled_ &&
                (!scene_.hasRasterCacheState(context.instance) || scene_.rasterCacheState(context.instance).eligible);
            const RasterWindow windowKind = cacheEligible ? RasterWindow::content : RasterWindow::exact;
            return windowedRasterRect(
                whole, *visible, chainRegionOfInterestOutset(*layer, 1 / context.renderScale), context.renderScale, maximumTextureDimension_,
                windowKind
            );
        }
        // A backdrop's filters carry the mapping's scale (`Filter::carriesAxisScale`), so their reach
        // in this context's points does too, as its margin does (`DeferredGroup::targetMargin`).
        const double reach = chainReach(*layer) * std::max(std::fabs(context.mapping.scaleX), std::fabs(context.mapping.scaleY));
        return windowedRasterRect(whole, *visible, reach, context.renderScale, maximumTextureDimension_, RasterWindow::exact);
    }();
    if (raster.valid && layer->capturesBackdrop() && layer->filters().size() == 1 &&
        std::dynamic_pointer_cast<GlassBackgroundFilter>(layer->filters()[0])) {
        raster = alignedToEvenPixels(raster);
    }
    return raster;
}

ContextMapping FrameBuilder::sublayerMapping(const ContextMapping &mapping, size_t child) const {
    // A portal's replay root is placed as the replay places it (`SceneSnapshot::replayPlacement`).
    if (scene_.composition().nodes[child].mapped) {
        const auto placement = rectilinearPlacement(
            scene_.geometryTransform(child), scene_.anchor(child), scene_.position(child)
        );
        return mapping.transformed(placement.origin, placement.scaleX, placement.scaleY);
    }
    return mapping.translated(scene_.layoutOrigin(child));
}

std::shared_ptr<RenderContent> FrameBuilder::barrierForLayer(
    const std::shared_ptr<Layer> &layer,
    bool capturesBackdrop,
    const std::vector<std::shared_ptr<RenderContent>> &children,
    const RenderContext &childContext,
    const RasterRect &raster,
    const FilterChain &chain,
    double opacity,
    std::array<float, 3> tint,
    const RenderContext &context
) const {
    auto group = std::make_shared<DeferredGroup>();
    group->layer = layer;
    group->capturesBackdrop = capturesBackdrop;
    group->children = children;
    group->context = childContext;
    group->chain = chain;
    group->rasterRect = pointRect(raster, context.renderScale);
    const auto clip = outputClipForLayer(*layer, context);
    group->clipRect = clip ? projectionBoundsForRect(*clip) : ProjectionBounds{ProjectionBoundsKind::Unbounded, {}};
    group->opacity = opacity;
    group->tint = tint;
    group->layerMapping = context.mapping;
    if (capturesBackdrop) {
        const auto *backdrop = dynamic_cast<const BackdropLayer *>(layer.get());
        if (backdrop) {
            group->marginWidth = backdrop->marginWidth();
        }
        group->margin = std::max(chainInputMargin(*layer), group->marginWidth);
        if (backdrop && layer->filters().size() == 1 && std::dynamic_pointer_cast<GlassBackgroundFilter>(layer->filters()[0])) {
            const RenderContext space = rasterSpace(context);
            const auto bounds = backdrop->getBounds();
            group->captureLimit = projectionBoundsForRect(bounds ? space.mapping.apply(*bounds) : Rect{0, 0, 0, 0});
        }
    }

    auto entry = std::make_shared<RenderContent>();
    entry->layer = layer;
    entry->frame = intersectRects(group->rasterRect, rectForProjectionBounds(group->clipRect));
    entry->opacity = group->opacity;
    entry->tint = group->tint;
    entry->encoding = colorEncoding();
    entry->state = RenderState::Ready;
    entry->deferredGroup = group;
    entry->compositingMode = layer->compositingMode();
    return entry;
}

// MARK: Layer outputs

void FrameBuilder::beginOutputFrame() {
    ++outputFrame_;
    std::erase_if(outputs_, [](const auto &entry) { return entry.first.expired(); });
}

bool FrameBuilder::needsOutputUpdate(const std::shared_ptr<LayerOutput> &output) {
    auto &storage = outputs_[output];
    return output->updateMode() == LayerOutputUpdateMode::Live || !storage.result || storage.revision != output->updateRevision();
}

void FrameBuilder::discardOutputResults() {
    for (auto &[output, storage] : outputs_) {
        storage.result = nullptr;
    }
}

void FrameBuilder::publishOutput(
    size_t node,
    const std::shared_ptr<RenderContent> &result,
    const RenderContext &context,
    double opacity,
    std::array<float, 3> tint,
    const std::shared_ptr<void> &rendererIdentity,
    const OutputCopier &copy
) {
    const auto &layer = scene_.layers()[node];
    for (const auto &use : scene_.outputUses()) {
        if (use.source != node || !result || result->state == RenderState::Failed || (!result->surface && !result->solidColor) ||
            !use.output->bindRenderer(rendererIdentity)) {
            continue;
        }
        if (result->sdfElement) {
            // A field evaluated where it is read has no pixels to publish.
            continue;
        }
        // The output's size in its layer's points: a result on the target's grid under an
        // axis-aligned scale spans the mapping's scale times its
        // points; a raster in its layer's space has a unit mapping.
        const Size capturedSize{result->frame.size.width / context.mapping.scaleX, result->frame.size.height / context.mapping.scaleY};
        auto &storage = outputs_[use.output];
        if (storage.frame == outputFrame_) {
            continue;
        }
        if (storage.revision == use.output->updateRevision() && storage.result &&
            use.output->updateMode() == LayerOutputUpdateMode::Manual) {
            continue;
        }
        if (result->solidColor) {
            // A solid fill needs no pixels: the stored result draws the color over the output.
            storage.result = std::make_shared<RenderContent>(*result);
            storage.result->opacity = opacity;
            storage.result->tint = tint;
            use.output->setCapturedSize(capturedSize);
            storage.revision = use.output->updateRevision();
            storage.frame = outputFrame_;
            continue;
        }
        Size publishedSize = capturedSize;
        std::optional<Rect> placement;
        const auto layerPixels = outputLayerPixels(*layer, *result, context);
        if (layerPixels) {
            publishedSize = standardized(layer->bounds()).size;
        } else {
            placement = outputPlacement(*layer, *result, context);
            if (placement) {
                publishedSize = standardized(layer->bounds()).size;
            }
        }
        const SurfaceRef published = copy({layer.get(), result, layerPixels, storage.result ? storage.result->surface : nullptr});
        if (!published) {
            continue;
        }
        storage.result = std::make_shared<RenderContent>(*result);
        storage.result->surface = published;
        const auto &description = published->description();
        const double atlasWidth = (description.requestedWidth > 0 && description.allocatedWidth > 0)
            ? static_cast<double>(description.requestedWidth) / static_cast<double>(description.allocatedWidth)
            : 1.0;
        const double atlasHeight = (description.requestedHeight > 0 && description.allocatedHeight > 0)
            ? static_cast<double>(description.requestedHeight) / static_cast<double>(description.allocatedHeight)
            : 1.0;
        storage.result->atlasRect = storage.result->sampleRect = {0, 0, atlasWidth, atlasHeight};
        storage.result->opacity = result->encoding.kind == RenderContentKind::Color ? opacity : 1;
        storage.result->tint = result->encoding.kind == RenderContentKind::Color ? tint : std::array<float, 3>{1, 1, 1};
        storage.placement = placement;
        use.output->setCapturedSize(publishedSize);
        storage.revision = use.output->updateRevision();
        storage.frame = outputFrame_;
    }
}

std::shared_ptr<RenderContent> FrameBuilder::resolvedOutput(
    const std::shared_ptr<RenderContent> &reference,
    const std::shared_ptr<void> &rendererIdentity,
    const std::function<SurfaceRef()> &errorSurface
) const {
    if (!reference->referencedOutput) {
        return reference;
    }
    const auto output = reference->referencedOutput;
    if (!output->bindRenderer(rendererIdentity)) {
        auto error = std::make_shared<RenderContent>(*reference);
        error->referencedOutput.reset();
        error->surface = errorSurface();
        error->atlasRect = error->sampleRect = {0, 0, 1, 1};
        return error;
    }
    const auto found = outputs_.find(output);
    if (found == outputs_.end() || !found->second.result || found->second.revision != output->updateRevision() ||
        (output->updateMode() == LayerOutputUpdateMode::Live && found->second.frame != outputFrame_)) {
        return nullptr;
    }
    auto result = std::make_shared<RenderContent>(*found->second.result);
    result->layer = reference->layer;
    if (result->encoding.kind == RenderContentKind::Field) {
        // Output content placement never stretches a distance field through color gravity.
        result->frame.origin = reference->frame.origin;
        result->opacity = 1;
    } else {
        result->frame = reference->frame;
        if (const auto &placement = found->second.placement) {
            // The source drew less than its bounds: its pixels take their part of the frame.
            const auto frame = reference->frame;
            result->frame = {
                frame.origin.x + placement->origin.x * frame.size.width,
                frame.origin.y + placement->origin.y * frame.size.height,
                placement->size.width * frame.size.width,
                placement->size.height * frame.size.height,
            };
        }
        result->opacity *= reference->opacity;
        for (size_t channel = 0; channel < 3; ++channel) {
            result->tint[channel] *= reference->tint[channel];
        }
    }
    copyRoundedClips(*reference, *result);
    return result;
}

} // namespace ipr::rendering
