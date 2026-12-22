//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/BlurKernel.h"
#include "Rendering/LayerGeometry.h"
#include "Rendering/Shadow/PathShadowMask.h"
#include "Rendering/Shadow/ShadowGeometry.h"
#include "Rendering/Shadow/ShadowPart.h"
#include <algorithm>
#include <cmath>

namespace ipr::rendering {

namespace {

/// Crops `frame` and its texture rect by the same fractions to the context's clip
/// (`cropRenderContent`); false when nothing is left.
bool cropToClip(Rect &frame, Rect &textureRect, const RenderContext &context) {
    return cropRenderContent(frame, textureRect, context.clipRect ? cropBounds(*context.clipRect) : std::nullopt);
}

/// A shadow part's composite entry: the part's frame and texture rect, the context's opacity and
/// tint, the primary surface and the part's draw.
std::shared_ptr<RenderContent> shadowEntry(
    const std::shared_ptr<Layer> &layer,
    const Rect &frame,
    const Rect &textureRect,
    const RenderContext &context,
    const SurfaceRef &primary,
    std::shared_ptr<const ShadowDraw> draw
) {
    auto entry = std::make_shared<RenderContent>();
    entry->layer = layer;
    entry->frame = frame;
    entry->atlasRect = textureRect;
    entry->sampleRect = {0, 0, 1, 1};
    entry->opacity = context.opacity;
    entry->tint = context.tint;
    entry->surface = primary;
    entry->shadowDraw = std::move(draw);
    return entry;
}

} // namespace

void FrameBuilder::appendShadowContents(
    size_t node,
    const RenderContext &context,
    ContentList &contents,
    bool inverted,
    FrameTraversalBackend &backend
) {
    const auto &layer = scene_.layers()[node];
    if (!scene_.nodes()[node].hasShadow || layer->invertsShadow() != inverted) {
        return;
    }
    ShadowBackend &shadows = backend.shadows();
    const bool punchout = layer->punchoutShadow() && !inverted;
    const float radius = static_cast<float>(layer->shadowRadius());
    const auto rawOffset = layer->shadowOffset();
    const Point offset{static_cast<float>(rawOffset.x), static_cast<float>(rawOffset.y)};
    ShadowGeometry geometry;
    std::shared_ptr<const Path> path;
    if (layer->shadowPathIsBounds()) {
        geometry = shadowGeometry(layer->bounds(), layer->cornerRadii(), layer->cornerCurve(), radius, offset, true, punchout);
        if (geometry.kind == ShadowGeometryKind::Path) {
            path = shadowCache_.lookupRoundedRectPath(layer->bounds(), layer->cornerRadii(), layer->cornerCurve(), shadows.clock());
        }
    } else {
        path = shadowCache_.pathForLayer(layer);
        if (path) {
            if (const auto rectangle = rectangularShadowPath(*path, radius)) {
                geometry = shadowGeometry(*rectangle, {}, CornerCurve::Circular, radius, offset, true, punchout);
            }
        }
    }
    std::vector<ShadowPart> parts;
    SurfaceRef primary = backend.transparentSurface();
    SurfaceRef original;
    ShadowDrawKind kind = ShadowDrawKind::path;
    if (geometry.kind == ShadowGeometryKind::Path) {
        auto raster = shadowCache_.rasterForPath(path, radius, static_cast<float>(layer->contentsScale()), punchout);
        if (!raster) {
            shadowDiagnostics_.report(DiagnosticLevel::Error, "PathShadow", "shadow mask preparation failed");
            contents.push_back(renderStateEntry(layer, RenderState::Failed, colorEncoding()));
            return;
        }
        auto found = shadowSurfaces_.find(raster);
        if (found == shadowSurfaces_.end()) {
            const std::vector<uint8_t> mask = blurredPathShadowMask(*raster);
            PathShadowSurfaces surfaces;
            if (!mask.empty()) {
                surfaces.blurred =
                    shadows.createMaskSurface(mask, raster->blurredWidth, raster->blurredHeight, context.frameMetrics.get());
                if (surfaces.blurred && raster->punchout) {
                    surfaces.original =
                        shadows.createMaskSurface(raster->pixels, raster->width, raster->height, context.frameMetrics.get());
                }
            }
            if (!surfaces.blurred || (raster->punchout && !surfaces.original)) {
                shadowDiagnostics_.report(
                    DiagnosticLevel::Error, "PathShadow", mask.empty() ? "invalid shadow raster" : "shadow mask allocation failed"
                );
                contents.push_back(renderStateEntry(layer, RenderState::Failed, colorEncoding()));
                return;
            }
            found = shadowSurfaces_.emplace(raster, std::move(surfaces)).first;
        }
        primary = found->second.blurred;
        original = found->second.original;
        parts = shadowPathParts(*raster, offset);
    } else {
        kind = geometry.kind == ShadowGeometryKind::RectangleLookup ? ShadowDrawKind::rectangle : ShadowDrawKind::rounded;
        if (kind == ShadowDrawKind::rectangle) {
            if (!shadowLookup_) {
                shadowLookup_ = shadows.createShadowLookupSurface(context.frameMetrics.get());
            }
            primary = shadowLookup_;
            if (!primary) {
                shadowDiagnostics_.report(DiagnosticLevel::Error, "PathShadow", "shadow lookup allocation failed");
                contents.push_back(renderStateEntry(layer, RenderState::Failed, colorEncoding()));
                return;
            }
        }
        parts = shadowAnalyticParts(geometry, inverted, punchout);
    }
    if (inverted && !parts.empty()) {
        const auto visible = context.visibleBounds();
        if (!visible) {
            shadowDiagnostics_.report(DiagnosticLevel::Error, "PathShadow", "inverted shadow requires a finite destination clip");
            contents.push_back(renderStateEntry(layer, RenderState::Failed, colorEncoding()));
            return;
        }
        Rect extent = parts.front().frame;
        for (const auto &part : parts) {
            const double right = std::max(extent.origin.x + extent.size.width, part.frame.origin.x + part.frame.size.width);
            const double bottom = std::max(extent.origin.y + extent.size.height, part.frame.origin.y + part.frame.size.height);
            extent.origin.x = std::min(extent.origin.x, part.frame.origin.x);
            extent.origin.y = std::min(extent.origin.y, part.frame.origin.y);
            extent.size = {right - extent.origin.x, bottom - extent.origin.y};
        }
        appendShadowSurround(parts, extent, context.mapping.inverse(*visible));
    }
    const auto color = layerShadowColor(*layer);
    const float opacity = static_cast<float>(layerShadowOpacityByte(*layer)) / 255.0f;
    const std::array<float, 4> packedColor{
        color.red * opacity,
        color.green * opacity,
        color.blue * opacity,
        color.alpha * opacity,
    };
    if (punchout && (kind == ShadowDrawKind::rounded || kind == ShadowDrawKind::rectangle)) {
        const bool filtered = shadowSourceFiltered({context.mapping.mapX(0) * context.renderScale, context.mapping.mapY(0) * context.renderScale});
        auto mesh = kind == ShadowDrawKind::rectangle ? shadowRectangleMesh(geometry.unoffsetBounds, offset, radius)
                                                      : shadowAnalyticMesh(geometry, filtered);
        if (mesh.vertices.empty() || mesh.indices.empty()) {
            return;
        }
        double minX = INFINITY;
        double minY = INFINITY;
        double maxX = -INFINITY;
        double maxY = -INFINITY;
        for (const auto &vertex : mesh.vertices) {
            minX = std::min<double>(minX, vertex.x);
            minY = std::min<double>(minY, vertex.y);
            maxX = std::max<double>(maxX, vertex.x);
            maxY = std::max<double>(maxY, vertex.y);
        }
        const Rect meshFrame{minX, minY, maxX - minX, maxY - minY};
        for (auto &vertex : mesh.vertices) {
            const auto mapped = context.mapping.apply(Point{vertex.x, vertex.y});
            vertex.x = mapped.x;
            vertex.y = mapped.y;
        }
        Rect frame = context.mapping.apply(meshFrame);
        Rect textureRect{0, 0, 1, 1};
        if (!cropToClip(frame, textureRect, context)) {
            return;
        }
        auto draw = std::make_shared<ShadowDraw>();
        draw->vertices = std::move(mesh.vertices);
        draw->indices = std::move(mesh.indices);
        draw->meshFrame = context.mapping.apply(meshFrame);
        draw->color = packedColor;
        draw->kind = kind;
        draw->punchout = true;
        draw->sourceKind = geometry.sourceKind;
        std::copy(geometry.coefficients.begin(), geometry.coefficients.end(), draw->coefficients.begin());
        draw->sourceParameters = geometry.sourceParameters;
        if (!shadows.prepareShadowMesh(*draw, shadowDiagnostics_, context.frameMetrics.get())) {
            contents.push_back(renderStateEntry(layer, RenderState::Failed, colorEncoding()));
            return;
        }
        contents.push_back(shadowEntry(layer, frame, textureRect, context, primary, std::move(draw)));
        return;
    }
    std::array<std::shared_ptr<ShadowDraw>, 4> sharedDraws;
    for (const auto &part : parts) {
        Rect frame = context.mapping.apply(part.frame);
        Rect textureRect = part.textureRect;
        Rect sourceFrame = frame;
        Rect sourceTextureRect = part.sourceRect;
        if (!cropToClip(frame, textureRect, context)) {
            continue;
        }
        cropToClip(sourceFrame, sourceTextureRect, context);
        const ShadowDrawKind partKind = part.solid ? ShadowDrawKind::solid : kind;
        auto draw = !punchout ? sharedDraws[static_cast<size_t>(partKind)] : nullptr;
        if (!draw) {
            draw = std::make_shared<ShadowDraw>();
            if (!punchout) {
                sharedDraws[static_cast<size_t>(partKind)] = draw;
            }
        }
        draw->source = original;
        draw->color = packedColor;
        draw->kind = partKind;
        draw->inverted = inverted && !part.solid;
        draw->punchout = punchout;
        draw->sourceKind = geometry.sourceKind;
        draw->sourceRect = punchout ? std::array<float, 4>{
            static_cast<float>(sourceTextureRect.origin.x),
            static_cast<float>(sourceTextureRect.origin.y),
            static_cast<float>(sourceTextureRect.origin.x + sourceTextureRect.size.width),
            static_cast<float>(sourceTextureRect.origin.y + sourceTextureRect.size.height),
        } : std::array<float, 4>{0, 0, 0, 0};
        std::copy(geometry.coefficients.begin(), geometry.coefficients.end(), draw->coefficients.begin());
        draw->sourceParameters = geometry.sourceParameters;
        contents.push_back(shadowEntry(layer, frame, textureRect, context, primary, draw));
    }
}

void FrameBuilder::collectShadowResources(double time) {
    shadowCache_.collect(time);
    std::erase_if(shadowSurfaces_, [](const auto &entry) { return entry.first.expired(); });
}

void FrameBuilder::discardShadowResources(bool lookup) {
    shadowCache_.clear();
    shadowSurfaces_.clear();
    if (lookup) {
        shadowLookup_.reset();
    }
}

std::vector<SurfaceRef> FrameBuilder::shadowSurfaces() const {
    std::vector<SurfaceRef> surfaces;
    surfaces.reserve(1 + 2 * shadowSurfaces_.size());
    if (shadowLookup_) {
        surfaces.push_back(shadowLookup_);
    }
    for (const auto &[raster, entry] : shadowSurfaces_) {
        if (entry.blurred) {
            surfaces.push_back(entry.blurred);
        }
        if (entry.original) {
            surfaces.push_back(entry.original);
        }
    }
    return surfaces;
}

std::optional<Rect> invertedImageShadowDomain(const Layer &layer, const RenderContext &context, const std::optional<Rect> &clip) {
    if (!layer.invertsShadow() || !layerHasImageShadow(layer)) {
        return std::nullopt;
    }
    const auto visible = context.visibleBounds();
    if (!visible) {
        return clip;
    }
    return clip ? intersection(*visible, *clip) : visible;
}

void appendImageShadowEntries(
    const Layer &layer,
    const std::shared_ptr<RenderContent> &entry,
    const std::shared_ptr<RenderContent> &shadow,
    std::vector<std::shared_ptr<RenderContent>> &entries
) {
    const bool inverted = layer.invertsShadow();
    if (shadow && !inverted) {
        entries.push_back(shadow);
    }
    if (entry) {
        entries.push_back(entry);
    }
    if (shadow && inverted) {
        entries.push_back(shadow);
    }
}

std::shared_ptr<RenderContent> FrameBuilder::imageShadowGroup(
    const std::shared_ptr<Layer> &layer,
    const std::shared_ptr<RenderContent> &result,
    const std::shared_ptr<RenderContent> &shadow,
    const Rect &shadowRect,
    const Rect &layerRasterRect,
    const RenderContext &raster,
    const std::function<std::unique_ptr<RasterExecution>(const RenderContext &)> &execution,
    Rect &groupRect
) {
    const double scale = raster.renderScale;
    // Both on the raster's pixel grid, in pixels from its texel (0, 0).
    const auto pixels = [scale](double value) {
        return (int32_t)std::lround(value * scale);
    };
    const PixelBounds shadowPixels = {pixels(shadowRect.origin.x - layerRasterRect.origin.x),
        pixels(shadowRect.origin.y - layerRasterRect.origin.y), pixels(shadowRect.size.width), pixels(shadowRect.size.height)};
    const auto width = (int32_t)raster.drawablePixelSize.width;
    const auto height = (int32_t)raster.drawablePixelSize.height;
    const int32_t x0 = std::min(0, shadowPixels.x);
    const int32_t y0 = std::min(0, shadowPixels.y);
    const int32_t x1 = std::max(width, shadowPixels.x + shadowPixels.width);
    const int32_t y1 = std::max(height, shadowPixels.y + shadowPixels.height);
    if (x1 <= x0 || y1 <= y0) {
        return nullptr;
    }
    // The raster's context moved to that extent, as `RenderContext::configureOffscreen` places a raster.
    RenderContext group = raster;
    const Point delta{x0 / scale, y0 / scale};
    group.targetMapping = group.targetMapping.translated(delta);
    group.mapping.offset = {group.mapping.offset.x - delta.x, group.mapping.offset.y - delta.y};
    group.targetSize = {(x1 - x0) / scale, (y1 - y0) / scale};
    group.drawablePixelSize = {(double)(x1 - x0), (double)(y1 - y0)};
    group.clipRect = layerClipBounds(*layer, group.mapping);
    group.targetBounds = Rect{0, 0, group.targetSize.width, group.targetSize.height};
    const Rect shadowLocal = {(shadowPixels.x - x0) / scale, (shadowPixels.y - y0) / scale, shadowPixels.width / scale,
        shadowPixels.height / scale};
    const Rect layerLocal = {-x0 / scale, -y0 / scale, width / scale, height / scale};
    const auto clip = group.clipRect ? cropBounds(*group.clipRect) : std::nullopt;
    auto shadowEntry = entryCompositing(shadow, layer, cropBounds(shadowLocal), clip, 1, {1, 1, 1}, {}, std::nullopt);
    auto layerEntry = entryCompositing(result, layer, cropBounds(layerLocal), clip, 1, {1, 1, 1}, {}, std::nullopt);
    if (layerEntry) {
        appendRoundedClip(*layerEntry, *layer, group.mapping);
    }
    ContentList entries;
    appendImageShadowEntries(*layer, layerEntry, shadowEntry, entries);
    const auto groupExecution = execution(group);
    const SurfaceRef surface = groupExecution ? groupExecution->acquireRasterSurface() : nullptr;
    if (!surface) {
        return nullptr;
    }
    groupExecution->drawList(entries, surface, nullptr);
    groupRect = {layerRasterRect.origin.x + delta.x, layerRasterRect.origin.y + delta.y, group.targetSize.width, group.targetSize.height};
    return chainContentForLayer(layer, surface, colorEncoding(), group, true);
}

std::shared_ptr<RenderContent> FrameBuilder::imageShadowContent(
    const std::shared_ptr<Layer> &layer,
    const RenderContent &input,
    RasterExecution &execution,
    const Rect &layerRasterRect,
    const std::optional<Rect> &invertedDomain,
    Rect &rasterRect
) {
    if (!input.surface || input.encoding.kind != RenderContentKind::Color) {
        return nullptr;
    }
    const bool inverted = layer->invertsShadow();
    const RenderContext &context = execution.context();
    const double renderScale = context.renderScale;
    // Scale blur sigma and shadow offset into the axis-aligned raster pixel grid.
    const float radius = static_cast<float>(layer->shadowRadius());
    const double scaleX = renderScale * std::fabs(context.mapping.scaleX);
    const double scaleY = renderScale * std::fabs(context.mapping.scaleY);
    BlurParameters parameters;
    parameters.sigmaX = static_cast<float>(scaleX) * radius;
    parameters.sigmaY = static_cast<float>(scaleY) * radius;
    parameters.offsetX = static_cast<float>(renderScale * context.mapping.scaleX * layer->shadowOffset().x);
    parameters.offsetY = static_cast<float>(renderScale * context.mapping.scaleY * layer->shadowOffset().y);
    // When punching out a non-inverted shadow, keep the source bound on the upsample's second unit.
    parameters.keepSource = layer->punchoutShadow() && !inverted;
    const int32_t width = (int32_t)context.drawablePixelSize.width;
    const int32_t height = (int32_t)context.drawablePixelSize.height;
    if (width < 1 || height < 1) {
        return nullptr;
    }
    const auto anchor = context.targetPixelGridAnchor();
    const PixelBounds contentBounds = {anchor[0], anchor[1], width, height};
    // Offset the source bounds and expand by the Gaussian blur reach in whole pixels.
    const int32_t reachX = (int32_t)std::ceil(3.0 * parameters.sigmaX) + 1;
    const int32_t reachY = (int32_t)std::ceil(3.0 * parameters.sigmaY) + 1;
    const int32_t x0 = (int32_t)std::floor(contentBounds.x + parameters.offsetX) - reachX;
    const int32_t y0 = (int32_t)std::floor(contentBounds.y + parameters.offsetY) - reachY;
    const int32_t x1 = (int32_t)std::ceil(contentBounds.x + contentBounds.width + parameters.offsetX) + reachX;
    const int32_t y1 = (int32_t)std::ceil(contentBounds.y + contentBounds.height + parameters.offsetY) + reachY;
    PixelBounds destination = {x0, y0, x1 - x0, y1 - y0};
    if (inverted) {
        if (!invertedDomain || !(invertedDomain->size.width > 0) || !(invertedDomain->size.height > 0)) {
            return nullptr;
        }
        const double left = anchor[0] + (invertedDomain->origin.x - layerRasterRect.origin.x) * renderScale;
        const double top = anchor[1] + (invertedDomain->origin.y - layerRasterRect.origin.y) * renderScale;
        const auto dx0 = (int32_t)std::floor(left);
        const auto dy0 = (int32_t)std::floor(top);
        const auto dx1 = (int32_t)std::ceil(left + invertedDomain->size.width * renderScale);
        const auto dy1 = (int32_t)std::ceil(top + invertedDomain->size.height * renderScale);
        if (dx1 <= dx0 || dy1 <= dy0) {
            return nullptr;
        }
        destination = {dx0, dy0, dx1 - dx0, dy1 - dy0};
    }
    PixelBounds sourceBounds = contentBounds;
    const SurfaceRef source = execution.prepareBlurSource(input, sourceBounds);
    if (!source) {
        return nullptr;
    }
    BlurSurfaces surfaces;
    surfaces.sourceBounds = sourceBounds;
    surfaces.sourceAllocatedWidth = (int32_t)source->description().allocatedWidth;
    surfaces.sourceAllocatedHeight = (int32_t)source->description().allocatedHeight;
    surfaces.destinationBounds = destination;
    surfaces.destinationClip = {destination};
    surfaces.compositeFunction =
        inverted ? BlurCompositeFunction::colorTimesInverseSourceAlpha : BlurCompositeFunction::colorTimesSourceAlpha;
    BlurDraw blur;
    blur.sequence = createBlurPassSequence(parameters, surfaces, execution.blurCapabilities());
    if (blur.sequence.outcome == BlurOutcome::none) {
        execution.releaseSurface(source);
        return nullptr;
    }
    blur.source = source;
    blur.sourceBounds = sourceBounds;
    blur.destinationBounds = destination;
    const DestinationPrecision precision = execution.destinationPrecision();
    blur.destinationFormat = intermediatePixelFormat(precision);
    blur.levelFormat = blurLevelPixelFormat(parameters, precision);
    const auto color = layerShadowColor(*layer);
    const float opacity = static_cast<float>(layerShadowOpacityByte(*layer)) / 255.0f;
    blur.color = {color.red * opacity, color.green * opacity, color.blue * opacity, color.alpha * opacity};
    const AttributionScope attribution(recorder_, RenderPassReason::shadow, layer.get());
    const SurfaceRef output = execution.drawBlur(blur);
    execution.releaseSurface(source);
    if (!output) {
        shadowDiagnostics_.report(DiagnosticLevel::Error, "Shadow", "the image shadow's blur could not run");
        return nullptr;
    }
    // The content fills the shadow's rectangle in the destination's points: the layer's raster origin plus the
    // extent's offset from the raster's texel (0, 0).
    rasterRect = {layerRasterRect.origin.x + (destination.x - anchor[0]) / renderScale,
        layerRasterRect.origin.y + (destination.y - anchor[1]) / renderScale, destination.width / renderScale,
        destination.height / renderScale};
    auto content = std::make_shared<RenderContent>();
    content->layer = layer;
    content->surface = output;
    content->pooled = true;
    content->frame = {0, 0, rasterRect.size.width, rasterRect.size.height};
    content->opacity = 1;
    const auto &description = output->description();
    content->atlasRect = content->sampleRect = {0, 0, destination.width / (double)description.allocatedWidth,
        destination.height / (double)description.allocatedHeight};
    content->encoding = colorEncoding();
    content->state = RenderState::Ready;
    return content;
}

} // namespace ipr::rendering
