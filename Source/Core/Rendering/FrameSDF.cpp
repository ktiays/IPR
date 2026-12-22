//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Diagnostics/Diagnostics.h"
#include "Rendering/FrameBuilder.h"
#include "Scene/GlassBackgroundFilter.h"
#include <algorithm>
#include <cmath>

// SDF layers: Core decides the field's form, retained surface, effect destination, regions, and
// field blur pass sequence; the backend draws fields and effects and executes the blur.

namespace ipr::rendering {

namespace {

bool nearValue(double a, double b, double tolerance) {
    return std::fabs(a - b) <= tolerance;
}

template <size_t N>
bool nearArray(const std::array<double, N> &a, const std::array<double, N> &b, double tolerance) {
    for (size_t index = 0; index < N; ++index) {
        if (!nearValue(a[index], b[index], tolerance)) {
            return false;
        }
    }
    return true;
}

bool fieldContainsBounds(const PixelBounds &outer, const PixelBounds &inner) {
    return inner.width > 0 && inner.height > 0 && outer.x <= inner.x && outer.y <= inner.y &&
           outer.x + outer.width >= inner.x + inner.width && outer.y + outer.height >= inner.y + inner.height;
}

std::optional<std::array<uint32_t, 4>> blurredFieldPixels(
    const SDFField &sdf, double gaussianRadius, const RenderContext &context
) {
    const size_t width = (size_t)context.drawablePixelSize.width;
    const size_t height = (size_t)context.drawablePixelSize.height;
    const double sigmaX = gaussianRadius * context.renderScale * std::fabs(context.mapping.scaleX);
    const double sigmaY = gaussianRadius * context.renderScale * std::fabs(context.mapping.scaleY);
    double minX = 0;
    double minY = 0;
    double maxX = (double)width;
    double maxY = (double)height;
    if (const auto domain = sdfRasterDomain(sdf, context.mapping, context.renderScale)) {
        const int insetX = static_cast<int>(kSDFGaussianExpansion * sigmaX);
        const int insetY = static_cast<int>(kSDFGaussianExpansion * sigmaY);
        minX = std::max(domain->origin.x + insetX, 0.0);
        minY = std::max(domain->origin.y + insetY, 0.0);
        maxX = std::min(domain->origin.x + domain->size.width - insetX, (double)width);
        maxY = std::min(domain->origin.y + domain->size.height - insetY, (double)height);
    }
    if (!(maxX > minX) || !(maxY > minY)) {
        return std::nullopt;
    }
    return std::array<uint32_t, 4>{
        (uint32_t)(size_t)minX,
        (uint32_t)(size_t)minY,
        (uint32_t)(size_t)(maxX - minX),
        (uint32_t)(size_t)(maxY - minY),
    };
}

} // namespace

void FrameBuilder::prepareSDFStates(const Size &drawablePixelSize, double renderScale, FrameBuildBackend &backend) {
    // Reclaim stale cached SDF surfaces from previous frames.
    sdfSurfaceCache_.collect(false);
    std::erase_if(retainedFieldDraws_, [](const auto &entry) { return entry.surface.expired(); });
    collectShadowResources(backend.currentTime());
    collectGradientResources();
    collectColorMapResources();
    // SDF cache budget: ten bytes per destination pixel, minimum 2 MiB.
    const uint64_t pixels = (uint64_t)std::max(0.0, drawablePixelSize.width) * (uint64_t)std::max(0.0, drawablePixelSize.height);
    sdfSurfaceCache_.setBudget(std::max<uint64_t>(10 * pixels, 2 * 1024 * 1024));
    sdfStates_.prepare(scene_, sdfInterframeCacheEnabled_);
    sdfSurfaceCache_.setUpdateSeed(sdfStates_.updateSeed());
    // Advance the source field even when all of its readers lie outside this frame's damage.
    // Portal copies use the source's decision. A change between analytic and stored samples can
    // change the pixels of every reader, including readers inside retained backdrop captures.
    const double time = backend.takeUpdateTime();
    const uint64_t limit = std::min<uint64_t>(maximumTextureDimension_, kSDFCacheSizeLimitCeiling);
    std::vector<NodeID> changedFields;
    size_t visibleSDFLayers = 0;
    for (const NodeID node : scene_.composition().executionOrder) {
        const auto *field = dynamic_cast<const SDFLayer *>(scene_.layers()[node].get());
        if (!field || !scene_.drawsVisibly(node)) {
            continue;
        }
        ++visibleSDFLayers;
        if (field->gaussianRadius() > 0 || !sdfStates_.version(*field)) {
            continue;
        }
        const auto state = sdfStates_.sharedState(*field);
        const auto transform = destinationTransform(scene_, node, renderScale);
        const auto bounds = roundedOutPixelBounds(scene_.geometry(node).boundingBox, transform);
        const bool wasEligible = state->cacheEligible();
        state->updateCacheEligible(time, transform, bounds, field->bounds(), limit, sdfCacheEnabled_);
        if (wasEligible != state->cacheEligible()) {
            changedFields.push_back(node);
        }
    }
    hasMultipleSDFLayers_ = visibleSDFLayers > 1;
    for (const NodeID fieldNode : changedFields) {
        scene_.damagePreparedNode(fieldNode);
    }
}

std::optional<SDFElementGroupNode> FrameBuilder::sdfElementGroupNode(size_t node, std::optional<SDFPadding> &padding) {
    const std::shared_ptr<Layer> &layer = scene_.layers()[node];
    const auto &model = static_cast<const SDFLayer &>(*layer);
    const auto state = sdfStates_.sharedState(model);
    const uint32_t cacheId = sdfStates_.cacheId(model);
    // A layer with a Gaussian node never reaches the cache.
    if (!state || cacheId == 0 || model.gaussianRadius() > 0) {
        return std::nullopt;
    }
    if (!state->cacheEligible()) {
        return std::nullopt;
    }
    // An Output field referenced by a filter on its superlayer takes the shadow offset of any glass
    // background filter on that superlayer, once per update (the glass reads its shape at that offset).
    const Layer *superlayer = layer->superlayer();
    if (superlayer && std::holds_alternative<SDFOutputEffect>(model.effect())) {
        bool named = false;
        for (const auto &binding : scene_.filterSources()) {
            named |= binding.source.get() == layer.get() && binding.consumer.get() == superlayer;
        }
        if (named) {
            for (const auto &filter : superlayer->filters()) {
                const auto *glass = dynamic_cast<const GlassBackgroundFilter *>(filter.get());
                const Point offset = state->shadowOffset();
                if (glass && offset.x == 0 && offset.y == 0) {
                    state->setShadowOffset({glass->dropShadow().offsetX, glass->dropShadow().offsetY});
                }
            }
        }
    }
    padding = SDFPadding{state->largestPadding(), kSDFCachedInnerPadding};
    return SDFElementGroupNode{{cacheId, state->version()}, state->shadowOffset(), state->takeChanged()};
}

std::shared_ptr<RenderContent> FrameBuilder::renderSDFLayer(size_t node, const RenderContext &context, RasterExecution &execution) {
    const std::shared_ptr<Layer> &layer = scene_.layers()[node];
    const auto &model = static_cast<const SDFLayer &>(*layer);
    std::optional<SDFPadding> cachedPadding;
    const auto group = sdfElementGroupNode(context.instance, cachedPadding);
    if (group && context.frameMetrics) {
        context.frameMetrics->sdfCacheGroups += 1;
    }
    const auto field = sdfField(model, cachedPadding);
    if (!field) {
        markUnsupported(layer);
        if (shouldReportLayerDiagnostic(layer, LayerDiagnosticUnsupportedField)) {
            IPR_REPORT_ERROR(
                "Renderer", static_cast<const void *>(layer.get()), " has an SDF element placed through a projective transform; it is not drawn"
            );
        }
        return renderStateEntry(layer, RenderState::Failed, fieldEncoding());
    }
    clearLayerDiagnostic(layer, LayerDiagnosticUnsupportedField);
    const uint32_t width = (uint32_t)(size_t)context.drawablePixelSize.width;
    const uint32_t height = (uint32_t)(size_t)context.drawablePixelSize.height;
    if (field->elements.empty() || width == 0 || height == 0) {
        // A field without elements is a typed empty: its readers draw nothing from it.
        auto empty = renderStateEntry(layer, RenderState::Empty, fieldEncoding(true));
        empty->frame = {0, 0, context.targetSize.width, context.targetSize.height};
        return std::holds_alternative<SDFOutputEffect>(model.effect()) ? empty : nullptr;
    }
    // Resolve the field over the raster domain: either an inline single element evaluated where
    // sampled, a rendered field surface (optionally Gaussian-blurred), or a retained cached surface.
    auto content = std::make_shared<RenderContent>();
    content->layer = layer;
    content->frame = {0, 0, context.targetSize.width, context.targetSize.height};
    content->opacity = 1;
    content->encoding = fieldEncoding();
    content->state = RenderState::Ready;
    // The region (x, y, width, height in the raster's pixels) an effect is drawn within.
    std::optional<std::array<uint32_t, 4>> scissor;
    // An element is evaluated where it is read only by the readers that take the inline form (the
    // glass, the effect): a filter of the layer's own and a layer output read the field's pixels.
    bool publishesOutput = false;
    for (const auto &use : scene_.outputUses()) {
        publishesOutput |= use.source == context.instance;
    }
    // An Output field not consumed by a filter is composited directly as content, so it needs a surface.
    const bool isOutput = std::holds_alternative<SDFOutputEffect>(model.effect());
    bool readByFilter = false;
    for (const auto &binding : scene_.filterSources()) {
        readByFilter |= binding.source.get() == layer.get();
    }
    const bool shareWithinFrame = scene_.instanceCount(layer.get()) > 1;
    const bool drawsInDestination = !isOutput && scene_.drawsSDFEffectInDestination(context.instance);
    const bool retainsForOpacity = !isOutput && scene_.retainsSDFEffectForOpacity(context.instance);
    const FrameSDFKey frameKey{
        layer.get(),
        context.mapping,
        context.renderScale,
        context.drawablePixelSize,
        context.targetPixelGridAnchor(),
        drawsInDestination,
        retainsForOpacity,
        publishesOutput,
        readByFilter,
        execution.destinationPrecision(),
    };
    if (shareWithinFrame) {
        for (const FrameSDFEntry &cached : frameSDFCache_) {
            if (cached.key == frameKey) {
                return std::make_shared<RenderContent>(*cached.content);
            }
            if (!cached.unclipped || cached.key.layer != frameKey.layer ||
                cached.key.mapping.scaleX != frameKey.mapping.scaleX ||
                cached.key.mapping.scaleY != frameKey.mapping.scaleY ||
                cached.key.renderScale != frameKey.renderScale ||
                cached.key.drawsInDestination != frameKey.drawsInDestination ||
                cached.key.retainsForOpacity != frameKey.retainsForOpacity ||
                cached.key.publishesOutput != frameKey.publishesOutput ||
                cached.key.readByFilter != frameKey.readByFilter ||
                cached.key.precision != frameKey.precision) {
                continue;
            }
            const double dx = frameKey.mapping.mapX(0) - cached.key.mapping.mapX(0);
            const double dy = frameKey.mapping.mapY(0) - cached.key.mapping.mapY(0);
            const double dxPx = dx * frameKey.renderScale;
            const double dyPx = dy * frameKey.renderScale;
            const double rdx = std::round(dxPx);
            const double rdy = std::round(dyPx);
            if (std::fabs(dxPx - rdx) > 1e-5 || std::fabs(dyPx - rdy) > 1e-5) {
                continue;
            }
            const int32_t shiftX = static_cast<int32_t>(std::llround(rdx));
            const int32_t shiftY = static_cast<int32_t>(std::llround(rdy));
            // Keep the global pixel grid anchor identical so Gaussian blur downsample phases match bit-for-bit.
            if (frameKey.anchor[0] + shiftX != cached.key.anchor[0] ||
                frameKey.anchor[1] + shiftY != cached.key.anchor[1]) {
                continue;
            }
            const int32_t shiftedX = cached.outputPixels.x + shiftX;
            const int32_t shiftedY = cached.outputPixels.y + shiftY;
            if (shiftedX >= 1 && shiftedY >= 1 &&
                shiftedX + cached.outputPixels.width + 1 <= static_cast<int32_t>(width) &&
                shiftedY + cached.outputPixels.height + 1 <= static_cast<int32_t>(height)) {
                auto reused = std::make_shared<RenderContent>(*cached.content);
                reused->frame.origin.x += dx;
                reused->frame.origin.y += dy;
                return reused;
            }
        }
    }
    const auto storeFrameSDF = [&](const std::shared_ptr<RenderContent> &produced,
                                   bool allowShiftedReuse,
                                   const std::array<uint32_t, 4> &outputBounds) {
        if (!shareWithinFrame || !produced || produced->state != RenderState::Ready) {
            return;
        }
        const bool hasSurface = produced->surface != nullptr ||
            (produced->sdfEffectDraw && produced->sdfEffectDraw->field && produced->sdfEffectDraw->field->surface != nullptr);
        if (!hasSurface) {
            return;
        }
        if (produced->pooled && produced->surface) {
            frameOwnedSDFSurfaces_.push_back(produced->surface);
            produced->pooled = false;
        }
        const PixelBounds outPx{
            static_cast<int32_t>(outputBounds[0]),
            static_cast<int32_t>(outputBounds[1]),
            static_cast<int32_t>(outputBounds[2]),
            static_cast<int32_t>(outputBounds[3]),
        };
        const bool unclipped = allowShiftedReuse &&
            outPx.x >= 1 && outPx.y >= 1 &&
            outPx.x + outPx.width + 1 <= static_cast<int32_t>(width) &&
            outPx.y + outPx.height + 1 <= static_cast<int32_t>(height);
        frameSDFCache_.push_back({frameKey, std::make_shared<RenderContent>(*produced), unclipped, outPx});
    };
    std::shared_ptr<CachedSurface> retained;
    if (group && field->domain) {
        const double scale = context.renderScale;
        const Rect domain = context.mapping.apply(*field->domain);
        const double minX = std::floor(domain.origin.x * scale);
        const double minY = std::floor(domain.origin.y * scale);
        const double maxX = std::ceil((domain.origin.x + domain.size.width) * scale);
        const double maxY = std::ceil((domain.origin.y + domain.size.height) * scale);
        const PixelBounds inputDomain{(int32_t)minX, (int32_t)minY, (int32_t)(maxX - minX), (int32_t)(maxY - minY)};
        const ProjectionMatrix transform{context.mapping.scaleX * scale, 0, 0, 0, context.mapping.scaleY * scale, 0,
            context.mapping.mapX(0) * scale, context.mapping.mapY(0) * scale, 1};
        SDFRetainOutcome outcome = SDFRetainOutcome::Uncached;
        retained = sdfRetainSurface(
            sdfSurfaceCache_,
            *group,
            inputDomain,
            transform,
            model.bounds(),
            [&](const PixelBounds &allocation) -> std::shared_ptr<CachedSurface> {
                if (allocation.width <= 0 || allocation.height <= 0) {
                    return nullptr;
                }
                // The group's input, the elements' node, drawn over the allocation.
                RenderContext surfaceContext = context;
                surfaceContext.mapping = context.mapping.offsetBy({-allocation.x / scale, -allocation.y / scale});
                surfaceContext.drawablePixelSize = {(double)allocation.width, (double)allocation.height};
                surfaceContext.targetSize = {allocation.width / scale, allocation.height / scale};
                auto draw = sdfFieldDraw(*field, model, surfaceContext, allocation.width, allocation.height);
                auto cached = std::make_shared<CachedSurface>();
                cached->surface = drawRetainedField(std::move(draw), allocation, execution);
                if (!cached->surface) {
                    return nullptr;
                }
                cached->bytes = (uint64_t)allocation.width * (uint64_t)allocation.height * 8;
                return cached;
            },
            outcome
        );
        if (outcome == SDFRetainOutcome::Drawn && retained && retained->surface) {
            sdfSurfaceCache_.deferRelease(retained->surface);
        }
        if (context.frameMetrics) {
            switch (outcome) {
                case SDFRetainOutcome::Reused:
                    context.frameMetrics->sdfCacheHits += 1;
                    break;
                case SDFRetainOutcome::Stored:
                    context.frameMetrics->sdfCacheStores += 1;
                    break;
                case SDFRetainOutcome::Drawn:
                    context.frameMetrics->sdfCacheUnstored += 1;
                    break;
                case SDFRetainOutcome::Uncached:
                    break;
            }
        }
    }
    if (retained) {
        const auto &surface = *retained;
        const double scale = context.renderScale;
        content->surface = surface.surface;
        content->pooled = false;
        content->frame = {surface.bounds.x / scale, surface.bounds.y / scale, surface.bounds.width / scale, surface.bounds.height / scale};
        content->atlasRect = content->sampleRect = {0, 0, 1, 1};
        // Clip the effect to the retained surface's bounds within the raster.
        const int32_t minX = std::clamp(surface.bounds.x, int32_t{0}, static_cast<int32_t>(width));
        const int32_t minY = std::clamp(surface.bounds.y, int32_t{0}, static_cast<int32_t>(height));
        const int32_t maxX = std::clamp(surface.bounds.x + surface.bounds.width, minX, static_cast<int32_t>(width));
        const int32_t maxY = std::clamp(surface.bounds.y + surface.bounds.height, minY, static_cast<int32_t>(height));
        scissor = std::array<uint32_t, 4>{
            static_cast<uint32_t>(minX),
            static_cast<uint32_t>(minY),
            static_cast<uint32_t>(maxX - minX),
            static_cast<uint32_t>(maxY - minY),
        };
    } else if (field->inlinesElement && !group && layer->filters().empty() && !publishesOutput && (!isOutput || readByFilter)) {
        const auto &element = field->elements.front();
        auto inlined = sdfInlineElement(element, context.mapping);
        inlined.frame = content->frame;
        content->sdfElement = inlined;
        content->atlasRect = content->sampleRect = {0, 0, 1, 1};
        if (context.frameMetrics) {
            context.frameMetrics->sdfInlinedFields += 1;
        }
        // An effect draws the element's quad only.
        const Rect domain = context.mapping.apply(element.domain);
        const double scale = context.renderScale;
        const double minX = std::clamp(std::floor(domain.origin.x * scale), 0.0, (double)width);
        const double minY = std::clamp(std::floor(domain.origin.y * scale), 0.0, (double)height);
        const double maxX = std::clamp(std::ceil((domain.origin.x + domain.size.width) * scale), 0.0, (double)width);
        const double maxY = std::clamp(std::ceil((domain.origin.y + domain.size.height) * scale), 0.0, (double)height);
        scissor = std::array<uint32_t, 4>{(uint32_t)(size_t)minX, (uint32_t)(size_t)minY, (uint32_t)(size_t)(maxX - minX),
            (uint32_t)(size_t)(maxY - minY)};
    } else {
        const int border = !isOutput && !(model.gaussianRadius() > 0) ? kSDFEffectInputPadding : 0;
        RenderContext inputContext = context;
        inputContext.mapping = context.mapping.offsetBy({border / context.renderScale, border / context.renderScale});
        inputContext.drawablePixelSize = {(double)width + 2 * border, (double)height + 2 * border};
        inputContext.targetSize = {
            inputContext.drawablePixelSize.width / context.renderScale, inputContext.drawablePixelSize.height / context.renderScale
        };
        const auto anchor = context.targetPixelGridAnchor();
        const double scale = context.renderScale;
        const double absScaleX = std::fabs(inputContext.mapping.scaleX);
        const double absScaleY = std::fabs(inputContext.mapping.scaleY);
        const double sigmaX = model.gaussianRadius() * scale * absScaleX;
        const double sigmaY = model.gaussianRadius() * scale * absScaleY;
        const double smoothness = std::max(model.smoothness(), 0.0001);
        const double outerDraw = std::clamp(field->padding.outer, 1.0, kSDFPaddingLimit);
        const double innerDraw =
            model.gaussianRadius() > 0 || field->elements.size() > 1 ? kSDFPaddingLimit : field->padding.inner;
        const PixelBounds sourceGlobalBounds{
            anchor[0] - border,
            anchor[1] - border,
            static_cast<int32_t>(width + 2 * border),
            static_cast<int32_t>(height + 2 * border),
        };
        std::optional<std::array<uint32_t, 4>> requestedPixels;
        if (model.gaussianRadius() > 0) {
            requestedPixels = blurredFieldPixels(*field, model.gaussianRadius(), inputContext);
        } else {
            requestedPixels = std::array<uint32_t, 4>{0, 0, width + 2 * border, height + 2 * border};
        }

        std::vector<FrameSDFFieldElement> fieldElements;
        if (hasMultipleSDFLayers_ && requestedPixels) {
            fieldElements.reserve(field->elements.size());
            const auto globalPixel = [&](Point p) -> Point {
                const Point mapped = context.mapping.apply(p);
                return {anchor[0] + mapped.x * scale, anchor[1] + mapped.y * scale};
            };
            for (const auto &element : field->elements) {
                FrameSDFFieldElement item;
                item.subtraction = element.blendMode == SDFElementBlend::Subtraction;
                item.perCorner = element.perCorner;
                item.radii = element.radii;
                item.gradientMatrix = element.gradientMatrix;
                item.halfSize = element.halfSize;
                item.cornerBlend = element.blend;
                item.ovalization = element.ovalization;
                item.distanceScale = element.distanceScale;
                item.globalCorners = {
                    globalPixel(element.placement.apply({element.rect.origin.x, element.rect.origin.y})),
                    globalPixel(element.placement.apply(
                        {element.rect.origin.x + element.rect.size.width, element.rect.origin.y}
                    )),
                    globalPixel(element.placement.apply(
                        {element.rect.origin.x, element.rect.origin.y + element.rect.size.height}
                    )),
                };
                fieldElements.push_back(item);
            }
        }

        const FrameSDFFieldEntry *reusedField = nullptr;
        if (hasMultipleSDFLayers_ && requestedPixels) {
            const auto &reqPx = *requestedPixels;
            const PixelBounds reqOutputGlobal{
                sourceGlobalBounds.x + static_cast<int32_t>(reqPx[0]),
                sourceGlobalBounds.y + static_cast<int32_t>(reqPx[1]),
                static_cast<int32_t>(reqPx[2]),
                static_cast<int32_t>(reqPx[3]),
            };
            const int32_t blurMarginX =
                model.gaussianRadius() > 0 ? static_cast<int32_t>(std::ceil(kSDFGaussianExpansion * sigmaX)) : 0;
            const int32_t blurMarginY =
                model.gaussianRadius() > 0 ? static_cast<int32_t>(std::ceil(kSDFGaussianExpansion * sigmaY)) : 0;
            std::optional<PixelBounds> unblurredElementBounds;
            if (!(model.gaussianRadius() > 0)) {
                if (const auto elemDomain = sdfRasterDomain(*field, context.mapping, scale)) {
                    const int32_t minX = anchor[0] + static_cast<int32_t>(std::floor(elemDomain->origin.x));
                    const int32_t minY = anchor[1] + static_cast<int32_t>(std::floor(elemDomain->origin.y));
                    const int32_t maxX =
                        anchor[0] + static_cast<int32_t>(std::ceil(elemDomain->origin.x + elemDomain->size.width));
                    const int32_t maxY =
                        anchor[1] + static_cast<int32_t>(std::ceil(elemDomain->origin.y + elemDomain->size.height));
                    if (maxX > minX && maxY > minY) {
                        unblurredElementBounds = PixelBounds{minX, minY, maxX - minX, maxY - minY};
                    }
                }
            }
            for (const auto &entry : frameSDFFieldCache_) {
                if (entry.elements.size() != fieldElements.size() ||
                    !nearValue(entry.gaussianRadius, model.gaussianRadius(), 1e-6) ||
                    !nearValue(entry.sigmaX, sigmaX, 1e-5) || !nearValue(entry.sigmaY, sigmaY, 1e-5) ||
                    !nearValue(entry.renderScale, scale, 1e-6) || !nearValue(entry.absScaleX, absScaleX, 1e-6) ||
                    !nearValue(entry.absScaleY, absScaleY, 1e-6) ||
                    (fieldElements.size() > 1 && !nearValue(entry.smoothness, smoothness, 1e-6)) ||
                    entry.outerDraw + 1e-6 < outerDraw || entry.innerDraw + 1e-6 < innerDraw) {
                    continue;
                }
                if (!fieldContainsBounds(entry.outputGlobalBounds, reqOutputGlobal)) {
                    if (model.gaussianRadius() > 0 || !unblurredElementBounds) {
                        continue;
                    }
                    // For an unblurred field, every texel outside the elements' raster domain is
                    // uniform cleared exterior distance. Reuse a cached surface when each side either
                    // covers the requested bounds or leaves at least `border + 2` cleared texels
                    // beyond the elements' raster domain so neighbor clamping reads identical values.
                    const int32_t margin = border + 2;
                    const PixelBounds &elem = *unblurredElementBounds;
                    const int32_t entryRight = entry.outputGlobalBounds.x + entry.outputGlobalBounds.width;
                    const int32_t entryBottom = entry.outputGlobalBounds.y + entry.outputGlobalBounds.height;
                    const int32_t reqRight = reqOutputGlobal.x + reqOutputGlobal.width;
                    const int32_t reqBottom = reqOutputGlobal.y + reqOutputGlobal.height;
                    const int32_t elemRight = elem.x + elem.width;
                    const int32_t elemBottom = elem.y + elem.height;
                    const bool coversElement =
                        (entry.outputGlobalBounds.x <= reqOutputGlobal.x ||
                         entry.outputGlobalBounds.x <= elem.x - margin) &&
                        (entry.outputGlobalBounds.y <= reqOutputGlobal.y ||
                         entry.outputGlobalBounds.y <= elem.y - margin) &&
                        (entryRight >= reqRight || entryRight >= elemRight + margin) &&
                        (entryBottom >= reqBottom || entryBottom >= elemBottom + margin);
                    if (!coversElement) {
                        continue;
                    }
                }
                if (model.gaussianRadius() > 0) {
                    const int32_t entryRight = entry.sourceGlobalBounds.x + entry.sourceGlobalBounds.width;
                    const int32_t entryBottom = entry.sourceGlobalBounds.y + entry.sourceGlobalBounds.height;
                    const int32_t reqSourceRight = sourceGlobalBounds.x + sourceGlobalBounds.width;
                    const int32_t reqSourceBottom = sourceGlobalBounds.y + sourceGlobalBounds.height;
                    const int32_t reqOutRight = reqOutputGlobal.x + reqOutputGlobal.width;
                    const int32_t reqOutBottom = reqOutputGlobal.y + reqOutputGlobal.height;
                    const bool edgesValid =
                        (entry.sourceGlobalBounds.x == sourceGlobalBounds.x ||
                         entry.sourceGlobalBounds.x <= reqOutputGlobal.x - blurMarginX) &&
                        (entry.sourceGlobalBounds.y == sourceGlobalBounds.y ||
                         entry.sourceGlobalBounds.y <= reqOutputGlobal.y - blurMarginY) &&
                        (entryRight == reqSourceRight || entryRight >= reqOutRight + blurMarginX) &&
                        (entryBottom == reqSourceBottom || entryBottom >= reqOutBottom + blurMarginY);
                    if (!edgesValid) {
                        continue;
                    }
                }
                bool elementsMatch = true;
                for (size_t index = 0; index < fieldElements.size(); ++index) {
                    const auto &a = entry.elements[index];
                    const auto &b = fieldElements[index];
                    if (a.subtraction != b.subtraction || a.perCorner != b.perCorner ||
                        !nearArray(a.radii, b.radii, 1e-5) || !nearArray(a.gradientMatrix, b.gradientMatrix, 1e-5) ||
                        !nearArray(a.halfSize, b.halfSize, 1e-5) || !nearArray(a.cornerBlend, b.cornerBlend, 1e-5) ||
                        !nearValue(a.ovalization, b.ovalization, 1e-5) ||
                        !nearValue(a.distanceScale, b.distanceScale, 1e-5)) {
                        elementsMatch = false;
                        break;
                    }
                    for (size_t corner = 0; corner < 3; ++corner) {
                        if (!nearValue(a.globalCorners[corner].x, b.globalCorners[corner].x, 1e-4) ||
                            !nearValue(a.globalCorners[corner].y, b.globalCorners[corner].y, 1e-4)) {
                            elementsMatch = false;
                            break;
                        }
                    }
                    if (!elementsMatch) {
                        break;
                    }
                }
                if (elementsMatch) {
                    reusedField = &entry;
                    break;
                }
            }
        }

        if (reusedField) {
            const SurfaceRef &surface = reusedField->surface;
            const double allocatedWidth = (double)surface->description().allocatedWidth;
            const double allocatedHeight = (double)surface->description().allocatedHeight;
            content->surface = surface;
            content->pooled = false;
            content->frame = {
                (reusedField->outputGlobalBounds.x - anchor[0]) / scale,
                (reusedField->outputGlobalBounds.y - anchor[1]) / scale,
                reusedField->outputGlobalBounds.width / scale,
                reusedField->outputGlobalBounds.height / scale,
            };
            content->atlasRect = content->sampleRect = {
                0,
                0,
                reusedField->outputGlobalBounds.width / allocatedWidth,
                reusedField->outputGlobalBounds.height / allocatedHeight,
            };
            if (!(model.gaussianRadius() > 0)) {
                content->sampleRect = {
                    0,
                    0,
                    reusedField->renderedExtent.width / allocatedWidth,
                    reusedField->renderedExtent.height / allocatedHeight,
                };
            }
            scissor = border ? std::array<uint32_t, 4>{0, 0, width, height} : *requestedPixels;
        } else {
            SurfaceRef surface = drawFieldSurface(*field, model, inputContext, execution);
            // The surface's pixels the field covers (x, y, width, height).
            std::array<uint32_t, 4> pixels{0, 0, width + 2 * border, height + 2 * border};
            if (surface && model.gaussianRadius() > 0) {
                SurfaceRef blurred = blurredField(surface, *field, model.gaussianRadius(), inputContext, pixels, execution);
                execution.releaseSurface(surface);
                surface = blurred;
            }
            if (!surface) {
                return renderStateEntry(layer, RenderState::Failed, fieldEncoding());
            }
            const double allocatedWidth = (double)surface->description().allocatedWidth;
            const double allocatedHeight = (double)surface->description().allocatedHeight;
            content->surface = surface;
            content->pooled = true;
            content->frame = {((double)pixels[0] - border) / scale, ((double)pixels[1] - border) / scale, pixels[2] / scale, pixels[3] / scale};
            content->atlasRect = content->sampleRect = {0, 0, pixels[2] / allocatedWidth, pixels[3] / allocatedHeight};
            Size renderedExtent{(double)pixels[2], (double)pixels[3]};
            if (!(model.gaussianRadius() > 0)) {
                // Bind the field surface's initialized physical extent so screen-space derivative
                // helper lanes do not clamp to the logical region's last texel.
                renderedExtent = sdfFieldRenderExtent(
                    *field,
                    inputContext.mapping,
                    inputContext.renderScale,
                    inputContext.drawablePixelSize,
                    surface->description().allocatedWidth,
                    surface->description().allocatedHeight
                );
                content->sampleRect = {0, 0, renderedExtent.width / allocatedWidth, renderedExtent.height / allocatedHeight};
            }
            if (hasMultipleSDFLayers_ && frameSDFFieldCache_.size() < 16 && !fieldElements.empty()) {
                frameOwnedSDFSurfaces_.push_back(surface);
                content->pooled = false;
                FrameSDFFieldEntry cached;
                cached.elements = std::move(fieldElements);
                cached.smoothness = smoothness;
                cached.gaussianRadius = model.gaussianRadius();
                cached.sigmaX = sigmaX;
                cached.sigmaY = sigmaY;
                cached.renderScale = scale;
                cached.absScaleX = absScaleX;
                cached.absScaleY = absScaleY;
                cached.outerDraw = outerDraw;
                cached.innerDraw = innerDraw;
                cached.sourceGlobalBounds = sourceGlobalBounds;
                cached.outputGlobalBounds = {
                    sourceGlobalBounds.x + static_cast<int32_t>(pixels[0]),
                    sourceGlobalBounds.y + static_cast<int32_t>(pixels[1]),
                    static_cast<int32_t>(pixels[2]),
                    static_cast<int32_t>(pixels[3]),
                };
                cached.surface = surface;
                cached.renderedExtent = renderedExtent;
                frameSDFFieldCache_.push_back(std::move(cached));
            }
            // Clip the effect quad to the field surface pixels unless a border extends it.
            scissor = border ? std::array<uint32_t, 4>{0, 0, width, height} : pixels;
        }
    }
    if (std::holds_alternative<SDFOutputEffect>(model.effect())) {
        // The field is the layer's output content, consumed by filters referencing this layer.
        const std::array<uint32_t, 4> outputBounds = scissor.value_or(std::array<uint32_t, 4>{0, 0, width, height});
        storeFrameSDF(content, model.gaussianRadius() > 0 && !retained, outputBounds);
        return content;
    }
    if (drawsInDestination) {
        if (shareWithinFrame && content->pooled && content->surface) {
            frameOwnedSDFSurfaces_.push_back(content->surface);
            content->pooled = false;
        }
        auto effect = std::make_shared<SDFEffectContent>(SDFEffectContent{
            model.effect(), model.effectOffset(), sdfEffectNormalizesDistance(*field, model), context.drawablePixelSize
        });
        // The effect reads the field as it is now; the entry becomes the effect's quad below.
        auto draw = std::make_shared<SDFEffectDraw>();
        draw->effect = effect;
        draw->field = std::make_shared<RenderContent>(*content);
        draw->draws = std::make_shared<SDFEffectDraws>(
            sdfEffectDraws(*effect, sdfFieldRead(*content, context.renderScale), execution.destinationPrecision(), false)
        );
        content->sdfEffectDraw = std::move(draw);
        content->sdfEffect = std::move(effect);
        content->sdfElement.reset();
        content->frame = {0, 0, context.targetSize.width, context.targetSize.height};
        content->atlasRect = content->sampleRect = {0, 0, 1, 1};
        if (scissor) {
            const auto &region = *scissor;
            content->frame = {
                region[0] / context.renderScale, region[1] / context.renderScale, region[2] / context.renderScale, region[3] / context.renderScale
            };
            content->atlasRect = {region[0] / (double)width, region[1] / (double)height, region[2] / (double)width, region[3] / (double)height};
        }
        content->encoding = colorEncoding();
        storeFrameSDF(content, false, scissor.value_or(std::array<uint32_t, 4>{0, 0, width, height}));
        return content;
    }
    const std::array<uint32_t, 4> outputBounds = scissor.value_or(std::array<uint32_t, 4>{0, 0, width, height});
    RenderContext effectContext = context;
    effectContext.drawablePixelSize = {(double)outputBounds[2], (double)outputBounds[3]};
    effectContext.targetSize = {outputBounds[2] / context.renderScale, outputBounds[3] / context.renderScale};
    RenderContent effectInput = *content;
    effectInput.frame.origin.x -= outputBounds[0] / context.renderScale;
    effectInput.frame.origin.y -= outputBounds[1] / context.renderScale;
    const bool normalizesDistance = sdfEffectNormalizesDistance(*field, model);
    const DestinationPrecision precision = execution.destinationPrecision();
    const bool canShareEffect =
        shareWithinFrame && !content->pooled && content->surface && !content->sdfElement.has_value();
    const void *fieldSurfaceObject = content->surface ? content->surface->backendObject() : nullptr;
    const auto nearRect = [](const Rect &a, const Rect &b) {
        return nearValue(a.origin.x, b.origin.x, 1e-5) && nearValue(a.origin.y, b.origin.y, 1e-5) &&
               nearValue(a.size.width, b.size.width, 1e-5) && nearValue(a.size.height, b.size.height, 1e-5);
    };
    SurfaceRef output;
    bool outputPooled = true;
    if (canShareEffect && fieldSurfaceObject) {
        for (const auto &cached : frameSDFEffectCache_) {
            if (cached.layer == layer.get() && cached.fieldSurface == fieldSurfaceObject &&
                cached.outputWidth == outputBounds[2] && cached.outputHeight == outputBounds[3] &&
                nearValue(cached.renderScale, context.renderScale, 1e-6) &&
                cached.normalizesDistance == normalizesDistance && cached.retainsForOpacity == retainsForOpacity &&
                cached.precision == precision && nearRect(cached.inputFrame, effectInput.frame) &&
                nearRect(cached.atlasRect, effectInput.atlasRect) &&
                nearRect(cached.sampleRect, effectInput.sampleRect)) {
                output = cached.output;
                outputPooled = false;
                break;
            }
        }
    }
    if (!output) {
        const SDFEffectContent effect{
            model.effect(), model.effectOffset(), normalizesDistance, effectContext.drawablePixelSize
        };
        auto draws = sdfEffectDraws(effect, sdfFieldRead(effectInput, effectContext.renderScale), precision, retainsForOpacity);
        draws.layer = layer.get();
        output = (uint32_t)effectContext.drawablePixelSize.width && (uint32_t)effectContext.drawablePixelSize.height
                     ? execution.drawSDFEffect(draws, effectInput, {0, 0, outputBounds[2], outputBounds[3]}, effectContext)
                     : nullptr;
        if (output && canShareEffect && fieldSurfaceObject && frameSDFEffectCache_.size() < 16) {
            frameOwnedSDFSurfaces_.push_back(output);
            outputPooled = false;
            frameSDFEffectCache_.push_back({
                layer.get(),
                fieldSurfaceObject,
                effectInput.frame,
                effectInput.atlasRect,
                effectInput.sampleRect,
                outputBounds[2],
                outputBounds[3],
                context.renderScale,
                normalizesDistance,
                retainsForOpacity,
                precision,
                output,
            });
        }
    }
    if (content->pooled && content->surface) {
        execution.releaseSurface(content->surface);
    }
    if (!output) {
        return renderStateEntry(layer, RenderState::Failed, colorEncoding());
    }
    auto result = std::make_shared<RenderContent>();
    result->layer = layer;
    result->surface = output;
    result->pooled = outputPooled;
    result->frame = {outputBounds[0] / context.renderScale, outputBounds[1] / context.renderScale, effectContext.targetSize.width,
        effectContext.targetSize.height};
    result->opacity = 1;
    result->atlasRect = result->sampleRect = {0, 0, outputBounds[2] / (double)output->description().allocatedWidth,
        outputBounds[3] / (double)output->description().allocatedHeight};
    result->encoding = colorEncoding();
    result->state = RenderState::Ready;
    storeFrameSDF(result, true, outputBounds);
    return result;
}

void FrameBuilder::releaseFrameSDFSurfaces(FrameBuildBackend &backend) {
    for (const SurfaceRef &surface : frameOwnedSDFSurfaces_) {
        if (surface) {
            backend.releaseFrameSurface(surface);
        }
    }
    frameOwnedSDFSurfaces_.clear();
    frameSDFCache_.clear();
    frameSDFFieldCache_.clear();
    frameSDFEffectCache_.clear();
    hasMultipleSDFLayers_ = false;
}

SurfaceRef FrameBuilder::drawRetainedField(
    SDFFieldDraw draw, const PixelBounds &allocation, RasterExecution &execution
) {
    // Independent glass layers can request exactly the same shape in texture coordinates. Placement
    // stays on each cache item. Only immutable, separately allocated fields participate.
    const bool share = sdfInterframeCacheEnabled_ && draw.elements.size() == 1;
    if (share) {
        for (const auto &entry : retainedFieldDraws_) {
            if (draw.scissorWidth == entry.scissorWidth && draw.scissorHeight == entry.scissorHeight &&
                draw.elements.front() == entry.element) {
                if (auto surface = entry.surface.lock()) {
                    return surface;
                }
            }
        }
    }
    auto surface = execution.allocateRetainedFieldSurface(allocation);
    if (!surface || !execution.drawSDFField(draw, surface)) {
        return nullptr;
    }
    if (share) {
        // Bound comparisons and geometry storage even when a scene contains many distinct shapes.
        // This index holds no texture ownership and its eviction only costs another field draw.
        constexpr size_t kMaximumSharedFieldDraws = 32;
        if (retainedFieldDraws_.size() == kMaximumSharedFieldDraws) {
            retainedFieldDraws_.erase(retainedFieldDraws_.begin());
        }
        retainedFieldDraws_.push_back(
            {std::move(draw.elements.front()), draw.scissorWidth, draw.scissorHeight, surface}
        );
    }
    return surface;
}

SurfaceRef FrameBuilder::drawFieldSurface(
    const SDFField &field,
    const SDFLayer &layer,
    const RenderContext &context,
    RasterExecution &execution
) {
    const size_t width = (size_t)context.drawablePixelSize.width;
    const size_t height = (size_t)context.drawablePixelSize.height;
    if (width == 0 || height == 0) {
        return nullptr;
    }
    const SurfaceRef surface = execution.acquireFieldSurface(width, height);
    if (!surface) {
        return nullptr;
    }
    const auto &description = surface->description();
    const auto draw = sdfFieldDraw(field, layer, context, description.allocatedWidth, description.allocatedHeight);
    if (!execution.drawSDFField(draw, surface)) {
        execution.releaseSurface(surface);
        return nullptr;
    }
    return surface;
}

SurfaceRef FrameBuilder::blurredField(
    const SurfaceRef &field,
    const SDFField &sdf,
    double gaussianRadius,
    const RenderContext &context,
    std::array<uint32_t, 4> &pixels,
    RasterExecution &execution
) {
    const size_t width = (size_t)context.drawablePixelSize.width;
    const size_t height = (size_t)context.drawablePixelSize.height;
    const auto resolvedPixels = blurredFieldPixels(sdf, gaussianRadius, context);
    if (!resolvedPixels) {
        return nullptr;
    }
    pixels = *resolvedPixels;
    // `apply`'s σ in float: the axis scale times (gaussianRadius × the destination scale).
    const float sigma = (float)gaussianRadius * (float)context.renderScale;
    const auto anchor = context.targetPixelGridAnchor();
    const PixelBounds domain = {anchor[0] + (int32_t)pixels[0], anchor[1] + (int32_t)pixels[1], (int32_t)pixels[2], (int32_t)pixels[3]};
    BlurDraw blur;
    blur.source = field;
    blur.sourceBounds = {anchor[0], anchor[1], (int32_t)width, (int32_t)height};
    blur.sequence = sdfGaussianBlurSequence(
        (float)std::fabs(context.mapping.scaleX) * sigma,
        (float)std::fabs(context.mapping.scaleY) * sigma,
        blur.sourceBounds,
        (int32_t)field->description().allocatedWidth,
        (int32_t)field->description().allocatedHeight,
        domain,
        execution.blurCapabilities()
    );
    if (blur.sequence.outcome == BlurOutcome::none) {
        return nullptr;
    }
    // The blur levels and resolved field both use RGBA16Float to match the field's storage format.
    blur.destinationBounds = domain;
    blur.destinationFormat = PixelFormat::RGBA16Float;
    blur.levelFormat = PixelFormat::RGBA16Float;
    return execution.drawBlur(blur);
}

} // namespace ipr::rendering
