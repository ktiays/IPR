//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Frame content decisions: per-layer content preparation, standalone surfaces, atlas admission,
// drawn content regions, and layer content source selection.

#include "Rendering/ContentRegion.h"
#include "Rendering/FrameBuilder.h"
#include "Rendering/RasterGeometry.h"
#include "Rendering/RectGeometry.h"
#include "Scene/EncodedContent.h"

namespace ipr::rendering {

ProjectionBounds FrameBuilder::prepareContent(
    const std::shared_ptr<Layer> &layer,
    double renderScale,
    ContentBackend &backend,
    PreparedContent &prepared
) const {
    prepared = {};
    prepared.edgeMask = layer->allowsEdgeAntialiasing() ? layer->edgeAntialiasingMask() : 0;
    prepared.minification = layer->minificationFilter();
    prepared.magnification = layer->magnificationFilter();
    Rect rect = nullRect();
    // An SDF layer's field domain or an output reference's bounds: no rasterizer draws them.
    if (const auto bounds = intrinsicContentBounds(*layer, renderScale)) {
        return *bounds;
    }
    // An encoded content's size follows its layer's bounds unless it has its own
    // (`EncodedContent::drawnPixelSize`); it is drawn by its render task, never into an atlas.
    if (const auto encoded = std::dynamic_pointer_cast<const EncodedContent>(layer->content())) {
        const auto content = backend.contentForLayer(layer);
        prepared.encoded = true;
        const auto pixels = encoded->drawnPixelSize(layer->bounds().size, renderScale);
        if (content && pixels[0] > 0 && pixels[1] > 0) {
            const Size size = encoded->pixelSize()
                ? Size{pixels[0] * renderScale / encoded->scale(), pixels[1] * renderScale / encoded->scale()}
                : Size{static_cast<double>(pixels[0]), static_cast<double>(pixels[1])};
            rect = layer->contentBounds(size, renderScale);
            prepared.content = content;
        }
        return projectionBoundsForRect(rect);
    }
    const auto content = backend.contentForLayer(layer);
    const Size preparedSize = content ? backend.preparedSize(content, renderScale) : Size{0, 0};
    if (content && sizeIsDrawable(preparedSize)) {
        // The content bounds read the prepared size again, as the backend's `contentBounds` did.
        const auto contentForBounds = backend.contentForLayer(layer);
        const Size boundsSize = contentForBounds ? backend.preparedSize(contentForBounds, renderScale) : Size{0, 0};
        rect = layer->contentBounds(boundsSize, renderScale);
        prepared.content = content;
        if (solidFillsEnabled_) {
            if (const auto color = backend.prepareSolidFill(content)) {
                // Drawn from its color: no atlas slot and no raster.
                prepared.solidFill = std::array<double, 4>{color->red * color->alpha, color->green * color->alpha,
                    color->blue * color->alpha, color->alpha};
                return projectionBoundsForRect(rect);
            }
        }
        prepared.rastered = true;
    }
    return projectionBoundsForRect(rect);
}

void FrameBuilder::contentsPrepared(bool reused, size_t count) {
    if (!reused) {
        // A rebuilt table renumbers the nodes: nothing past its end survives.
        preparedContents_.resize(count);
    }
    hasEncodedContent_ = false;
    for (const auto &prepared : preparedContents_) {
        hasEncodedContent_ |= prepared.encoded;
        if (prepared.solidFill) {
            contentAtlases_.solidFills()[prepared.content] = *prepared.solidFill;
        } else if (prepared.rastered) {
            contentAtlases_.frameContents().push_back(prepared.content);
        }
    }
}

void FrameBuilder::prepareStandaloneResources(size_t node, const std::shared_ptr<RenderContext> &context, ContentBackend &backend) {
    const size_t instance = context->instance;
    if (!scene_.composition().nodes[instance].live || (!culledNodes_.empty() && culledNodes_[instance])) {
        return;
    }
    const auto &layer = scene_.layers()[node];
    const Rect contentRect = layerBounds(instance).contentRect;
    auto local = context;
    if (scene_.composition().nodes[instance].projected) {
        local->mapping = {};
        local->clipRect.reset();
        local->targetBounds.reset();
    }
    if (scene_.composition().nodes[instance].rastersOffscreen()) {
        local = offscreenContextForLayer(instance, *local);
        if (!local) {
            return;
        }
    } else {
        local->opacity *= scene_.opacity(instance);
        local->clipToLayer(*layer);
    }
    const ContentHandle content = layerContent(instance, backend);
    // An image allocates a mipmapped standalone surface only when sampled trilinearly; other contents
    // supply standalone surfaces as needed. Encoded content acquires its surface via its render task.
    const bool mipmapsImage = layer->minificationFilter() == ContentFilter::Trilinear;
    if (const auto encoded = std::dynamic_pointer_cast<const EncodedContent>(layer->content())) {
        if (!isNullRect(contentRect) && content != nullptr) {
            prepareEncodedContent(layer, encoded, content, context->renderScale, backend);
        }
    } else if (!isNullRect(contentRect) && !contentAtlases_.solidFills().count(content) &&
        content != nullptr && (!backend.isImageContent(content) || mipmapsImage)) {
        Size targetSize{contentRect.size.width * context->renderScale, contentRect.size.height * context->renderScale};
        if (!scene_.composition().nodes[instance].mapped &&
            !(scene_.geometryTransform(instance) == Transform3D{}) && backend.isImageContent(content)) {
            targetSize = {1, 1};
        }
        if (const SurfaceRef surface = backend.standaloneSurface(content, targetSize, *local)) {
            contentAtlases_.standaloneSurfaces()[layer] = surface;
        }
    }
    for (size_t childNode : scene_.composition().nodes[instance].children) {
        if (scene_.failed(childNode) || (!culledNodes_.empty() && culledNodes_[childNode])) {
            continue;
        }
        auto childContext = std::make_shared<RenderContext>(*local);
        childContext->instance = childNode;
        childContext->mapping = sublayerMapping(childContext->mapping, childNode);
        prepareStandaloneResources(childNode, childContext, backend);
    }
    if (const NodeID mask = scene_.composition().nodes[instance].mask;
        mask != noNode && !scene_.failed(mask) && scene_.composition().nodes[instance].rastersOffscreen()) {
        prepareStandaloneResources(mask, maskContextForLayer(instance, *local), backend);
    }
}

void FrameBuilder::prepareEncodedContent(
    const std::shared_ptr<Layer> &layer,
    const std::shared_ptr<const EncodedContent> &content,
    const ContentHandle &handle,
    double renderScale,
    ContentBackend &backend
) {
    auto &standalone = contentAtlases_.standaloneSurfaces();
    // A portal's replay of the layer draws the surface the layer's own instance made.
    if (standalone.contains(layer)) {
        return;
    }
    const auto pixels = content->drawnPixelSize(layer->bounds().size, renderScale);
    if (pixels[0] == 0 || pixels[1] == 0) {
        return;
    }
    if (pixels[0] > maximumTextureDimension_ || pixels[1] > maximumTextureDimension_) {
        encodedContentGate_.report(DiagnosticLevel::Error, "EncodedContent", diagnostics::message(
            "an encoded content of ", pixels[0], "x", pixels[1], " px exceeds the texture limit; content not drawn"
        ));
        return;
    }
    const AttributionScope attribution(recorder_, RenderPassReason::content, layer.get());
    EncodedContentDraw draw;
    draw.content = content;
    draw.width = pixels[0];
    draw.height = pixels[1];
    draw.format = content->pixelFormat();
    draw.parameters = content->parameters();
    draw.parametersRevision = content->parametersRevision();
    draw.target = backend.acquireContentSurface(draw.width, draw.height, draw.format);
    if (!draw.target) {
        encodedContentGate_.report(DiagnosticLevel::Error, "EncodedContent", "an encoded content's surface could not be allocated; content not drawn");
        return;
    }
    // The task is the frame's first write of the surface and precedes every operation that reads it:
    // standalone surfaces are prepared before the atlas update and the traversal record anything.
    if (!backend.drawEncodedContent(handle, draw)) {
        return;
    }
    standalone[layer] = draw.target;
    EncodedContentSurface surface{draw.target, draw.width, draw.height, nullptr};
    if (const auto matrix = encodedContentColorMatrix(*content)) {
        surface.colorMatrixDraw = std::make_shared<const ColorMatrixDraw>(colorMatrixFunction(*matrix, false, ColorMatrixMode::Premultiplied));
    }
    encodedContents_[layer.get()] = std::move(surface);
}

void FrameBuilder::prepareContentResources(const RenderContext &root, ContentBackend &backend) {
    encodedContents_.clear();
    if (!scene_.layers().empty() && (hasEncodedContent_ || backend.providesStandaloneSurfaces())) {
        prepareStandaloneResources(0, std::make_shared<RenderContext>(root), backend);
    }
    auto &standalone = contentAtlases_.standaloneSurfaces();
    // A native image's mip chain can serve all uses, including larger ones encountered first.
    std::unordered_map<ContentHandle, SurfaceRef> imageSurfaces;
    for (const auto &entry : standalone) {
        const ContentHandle content = backend.contentForLayer(entry.first);
        if (content && backend.isImageContent(content)) {
            imageSurfaces[content] = entry.second;
        }
    }
    for (size_t node = 0; node < scene_.layers().size(); ++node) {
        const auto &layer = scene_.layers()[node];
        // A hidden original can still have a live portal replay. Admit shared content from every
        // live instance; the admitted set deduplicates the rasterizers.
        if (!scene_.composition().nodes[node].live || isNullRect(layerBounds(node).contentRect)) {
            continue;
        }
        const ContentHandle content = layerContent(node, backend);
        if (!content || contentAtlases_.solidFills().count(content)) {
            continue;
        }
        // An encoded content is drawn only from its task's surface.
        if (node < preparedContents_.size() && preparedContents_[node].encoded) {
            continue;
        }
        const auto image = imageSurfaces.find(content);
        if (image != imageSurfaces.end() && layer->minificationFilter() == ContentFilter::Trilinear) {
            standalone[layer] = image->second;
        }
        if (!standalone.count(layer)) {
            contentAtlases_.atlasContents().insert(content);
        }
    }
}

void FrameBuilder::collectContentRegions(ContentBackend &backend) {
    auto &regions = contentAtlases_.contentRegions();
    for (size_t node = 0; node < contexts_.size(); ++node) {
        const std::shared_ptr<RenderContext> &context = contexts_[node];
        if (!scene_.composition().nodes[node].live || !context || reusesRaster(node) || reusesProjectionBase(node) || scene_.failed(node)) {
            continue;
        }
        const auto &layer = scene_.layers()[node];
        const Rect contentRect = layerBounds(context->instance).contentRect;
        if (isNullRect(contentRect) || isUnsupported(layer)) {
            continue;
        }
        const ContentHandle content = layerContent(node, backend);
        if (!content || !contentAtlases_.atlasContents().count(content)) {
            continue;
        }
        // The context `ownContentForLayer` draws with: a projected layer is drawn untransformed and
        // unclipped, an offscreen one in its raster, a direct one clipped to itself.
        const auto &composition = scene_.composition().nodes[node];
        std::shared_ptr<RenderContext> draw = std::make_shared<RenderContext>(*context);
        if (composition.projected) {
            draw->mapping = {};
            draw->clipRect.reset();
            draw->targetBounds.reset();
        }
        if (composition.rastersOffscreen()) {
            draw = offscreenContextForLayer(node, *draw);
            if (!draw) {
                continue;
            }
        } else {
            draw->clipToLayer(*layer);
        }
        const Size rasterSize = backend.preparedRasterSize(content, context->renderScale);
        const auto region = contentRegionForDraw(draw->mapping.apply(contentRect), {rasterSize.width, rasterSize.height}, draw->visibleBounds());
        if (!region) {
            continue;
        }
        const auto found = regions.find(content);
        regions[content] = united(found == regions.end() ? std::nullopt : std::optional<Rect>(found->second), *region);
    }
}

void FrameBuilder::updateAtlases(const RenderContext &root, ContentBackend &backend) {
    contentAtlases_.update(root.renderScale, maximumTextureDimension_, root.frameMetrics.get(), backend);
}

LayerContentSource FrameBuilder::contentSource(size_t node, ContentBackend &backend) {
    LayerContentSource source;
    const auto &layer = scene_.layers()[node];
    const ContentHandle content = layerContent(node, backend);
    if (!content) {
        return source;
    }
    source.exists = true;
    if (backend.preparationState(content) == RenderState::Failed) {
        source.failed = true;
        return source;
    }
    const auto &solidFills = contentAtlases_.solidFills();
    const auto solidFill = solidFills.find(content);
    if (solidFill != solidFills.end()) {
        source.solidColor = solidFill->second;
    }
    const auto &standalone = contentAtlases_.standaloneSurfaces();
    const auto found = standalone.find(layer);
    const SurfaceRef standaloneSurface = found != standalone.end() ? found->second : nullptr;
    source.surface = standaloneSurface;
    if (standaloneSurface || solidFill != solidFills.end()) {
        return source;
    }
    const ContentAtlasState &atlas = contentAtlases_.atlas(atlasKindForContent(backend.requiresHighPrecisionTexture(content)));
    const AtlasSlot *slot = nullptr;
    const auto it = atlas.indices.find(content);
    if (atlas.surface && it != atlas.indices.end() && atlas.slots[it->second].valid) {
        slot = &atlas.slots[it->second];
        source.surface = atlas.surface;
    } else if (const auto own = atlas.dedicated.find(content); own != atlas.dedicated.end() && own->second.slot.valid) {
        slot = &own->second.slot;
        source.surface = own->second.surface;
        source.window = own->second.window;
    }
    if (!slot) {
        source.failed = true;
        return source;
    }
    source.atlasSlot = true;
    source.slotRect = slot->rect;
    source.slotContentSize = {slot->contentSize.width, slot->contentSize.height};
    source.encoding = slot->encoding;
    source.rendersOpaque = backend.rendersOpaque(content);
    return source;
}

} // namespace ipr::rendering
