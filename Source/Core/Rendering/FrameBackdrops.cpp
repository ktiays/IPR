//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/LayerGeometry.h"
#include "Rendering/ProjectedClipGeometry.h"
#include "Rendering/Projection.h"
#include "Rendering/RectGeometry.h"
#include "Scene/BackdropLayer.h"
#include "Scene/BlurFilter.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Rendering/FilterChain.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/PortalLayer.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include <algorithm>
#include <cfloat>
#include <cmath>

// Backdrops, backdrop groups, their retained buffers, and deferred groups reached by a draw list:
// capture decisions, geometry, group buffer state, and draw routing. The backend executes copies,
// blur chains, in-place stages, and nested lists.

namespace ipr::rendering {

namespace {


const void *backendObject(const SurfaceRef &surface) {
    return surface ? surface->backendObject() : nullptr;
}

bool canReuseDirectVibrantCoverage(const RenderContent &child) {
    if (!child.compositesInParent || child.state != RenderState::Ready ||
        child.encoding.kind != RenderContentKind::Color || !child.surface || child.solidColor.has_value()) {
        return false;
    }
    if (child.gradientDraw || child.colorMatrixDraw || child.maskDraw || child.shadowDraw || child.sdfEffect ||
        child.deferredGroup || child.referencedOutput) {
        return false;
    }
    if (child.compositingMode != CompositingMode::SourceOver || child.opacity != 1.0f ||
        !child.roundedClips.empty() || hasEdgeCoverage(child.edgeCoverage) || child.mipmapped) {
        return false;
    }
    if (child.minificationFilter != ContentFilter::Linear ||
        child.magnificationFilter != ContentFilter::Linear) {
        return false;
    }
    return child.frame.size.width > 0.0 && child.frame.size.height > 0.0;
}

bool canFoldSolidVibrantCoverage(
    const RenderContent &child,
    const Layer &layer,
    bool drawsMesh,
    bool hasMask,
    bool hasImageShadow,
    bool hasConsumers
) {
    if (drawsMesh || hasMask || hasImageShadow || hasConsumers ||
        layer.compositingMode() != CompositingMode::SourceOver) {
        return false;
    }
    if (layer.filters().size() != 1) {
        return false;
    }
    const auto *vibrant = dynamic_cast<const VibrantColorMatrixFilter *>(layer.filters().front().get());
    if (!vibrant || vibrant->preservesSDRInput()) {
        return false;
    }
    if (!child.compositesInParent || child.state != RenderState::Ready ||
        child.encoding.kind != RenderContentKind::Color || child.surface || !child.solidColor.has_value()) {
        return false;
    }
    if (child.gradientDraw || child.colorMatrixDraw || child.maskDraw || child.shadowDraw || child.sdfEffect ||
        child.deferredGroup || child.referencedOutput) {
        return false;
    }
    if (child.compositingMode != CompositingMode::SourceOver || hasEdgeCoverage(child.edgeCoverage)) {
        return false;
    }
    return child.frame.size.width > 0.0 && child.frame.size.height > 0.0;
}

// The curve materializes the member's part of the shared texture on its own texel grid.
// The following blur can read that surface directly and leave a reduced result for composition.
bool filtersMemberOnCaptureGrid(const FilterChain &chain) {
    if (chain.nodes.size() < 2 || !dynamic_cast<const BlurFilter *>(chain.nodes.back().filter.get())) {
        return false;
    }
    const auto *curve = dynamic_cast<const LuminanceCurveMapFilter *>(chain.nodes.front().filter.get());
    return curve && static_cast<float>(curve->amount()) != 0.0f &&
           std::all_of(chain.nodes.begin() + 1, chain.nodes.end() - 1, [](const auto &node) {
               return !node.filter && node.colorMatrix.has_value();
           });
}

// Packing multiple material cards into a shared cleared blur atlas requires a bounded normalized
// blur and preceding pointwise stages that preserve transparent black around each slot's border.
bool canBatchMemberCaptureGrid(const FilterChain &chain, const Layer &layer) {
    const auto *blur = dynamic_cast<const BlurFilter *>(chain.nodes.back().filter.get());
    if (!blur || !blur->normalizesEdges() || !gaussianBlurBounds(*blur, &layer).has_value()) {
        return false;
    }
    for (size_t index = 1; index + 1 < chain.nodes.size(); ++index) {
        const auto &node = chain.nodes[index];
        if (!node.colorMatrix) {
            return false;
        }
        const auto op = emitColorMatrix(*node.colorMatrix, node.colorMatrixMode, {1, 1, 1, 1}, false).operation;
        const bool preservesZero =
            op == ColorOperation::Modulate || op == ColorOperation::Matrix3x3 ||
            op == ColorOperation::Matrix3x3Bias || op == ColorOperation::Matrix3x3BiasAlphaScale;
        if (!preservesZero) {
            return false;
        }
    }
    return true;
}

struct ComputedMemberCapture {
    ProjectionMatrix transform{};
    bool ownSpace = true;
    BackdropCaptureGeometry geometry;
};

std::optional<ComputedMemberCapture> computeMemberCapture(
    const SceneSnapshot &scene,
    const DeferredGroup &member,
    const BackdropState &state,
    const Layer &layer,
    const CaptureTarget &capture,
    double renderScale
) {
    const auto node = member.context.instance;
    const auto &mapping = member.layerMapping;
    ProjectionMatrix transform = {renderScale * mapping.scaleX, 0, 0, 0, renderScale * mapping.scaleY, 0,
        renderScale * (capture.offset.x + mapping.offset.x + mapping.scaleX * mapping.origin.x),
        renderScale * (capture.offset.y + mapping.offset.y + mapping.scaleY * mapping.origin.y), 1};
    std::array<double, 2> axisScale = {renderScale * mapping.scaleX, renderScale * mapping.scaleY};
    if (member.meshToList) {
        const auto &m = *member.meshToList;
        const double ox = capture.offset.x;
        const double oy = capture.offset.y;
        transform = {renderScale * (m[0] + ox * m[3]), renderScale * (m[1] + oy * m[3]), m[3],
            renderScale * (m[4] + ox * m[7]), renderScale * (m[5] + oy * m[7]), m[7],
            renderScale * (m[12] + ox * m[15]), renderScale * (m[13] + oy * m[15]), m[15]};
        axisScale = {renderScale * std::hypot(m[0], m[1]), renderScale * std::hypot(m[4], m[5])};
    }
    bool ownSpace = true;
    for (auto ancestor = scene.parentNode(node); ancestor != noNode; ancestor = scene.parentNode(ancestor)) {
        if (ancestor < scene.composition().nodes.size() && scene.composition().nodes[ancestor].projected) {
            ownSpace = false;
        }
    }
    const bool vibrantCoverage = node < scene.nodes().size() && scene.nodes()[node].drawsVibrantCoverage;
    PixelBounds clip{0, 0, (int32_t)capture.pixelSize.width, (int32_t)capture.pixelSize.height};
    if (!ownSpace && !vibrantCoverage) {
        clip = {clip.x + 1, clip.y + 1, clip.width - 2, clip.height - 2};
    }
    const auto geometry = backdropCaptureGeometry(
        *state.group,
        state,
        clip,
        axisScale,
        layer.filters(),
        transform,
        &layer
    );
    if (!geometry) {
        return std::nullopt;
    }
    return ComputedMemberCapture{transform, ownSpace, *geometry};
}

BackdropRegion captureCopyRegion(
    const BackdropGroup &group,
    const ComputedMemberCapture &computed
) {
    BackdropRegion region = computed.ownSpace ? group.visibleRegion : BackdropRegion{exteriorOf(computed.geometry.deviceRect)};
    if (computed.ownSpace) {
        const auto &core = group.items[computed.geometry.capturingItem].transform;
        const double dx = computed.transform[6] - core[6];
        const double dy = computed.transform[7] - core[7];
        const bool translated = computed.transform[0] == core[0] && computed.transform[4] == core[4] &&
            core[1] == 0 && core[3] == 0 && core[2] == 0 && core[5] == 0 && core[8] == 1;
        if (!translated || dx != std::round(dx) || dy != std::round(dy)) {
            region = {exteriorOf(computed.geometry.deviceRect)};
        } else if (dx != 0 || dy != 0) {
            for (auto &rect : region) {
                rect.x += (int32_t)dx;
                rect.y += (int32_t)dy;
            }
        }
    }
    return region;
}

// Damage is in frame pixels. Reuse requires the same sampling grid, source coverage and capture
// parameters on both frames. Local accumulators and projected captures have their own coordinates.
std::optional<PixelBounds> recaptureBounds(
    const SceneSnapshot &scene,
    const BackdropGroup &group,
    const BackdropCaptureGeometry &geometry,
    const BackdropRegion &coverage,
    Size sourceSize,
    uint64_t sourceFormat,
    bool compute
) {
    const auto &buffer = *group.buffer;
    const auto &previous = buffer.geometry;
    const auto &capturing = group.items[geometry.capturingItem];
    if (scene.fullDamage() || buffer.capturingLayerID != capturing.state->layerID ||
        buffer.capturingNode != capturing.node || buffer.captureRegion != coverage ||
        buffer.sourceTextureSize != sourceSize || buffer.sourceFormat != sourceFormat ||
        buffer.computeCopy != compute || previous.bufferRect != geometry.bufferRect ||
        previous.bufferTransform != geometry.bufferTransform ||
        previous.unscaledRect != geometry.unscaledRect || previous.scale != geometry.scale ||
        previous.edgesBounded != geometry.edgesBounded ||
        previous.edgesNormalized != geometry.edgesNormalized || previous.deviceRect != geometry.deviceRect ||
        previous.displacementExtent != geometry.displacementExtent || previous.corners != geometry.corners) {
        return std::nullopt;
    }
    PixelBounds visible;
    for (const auto &rect : coverage) {
        visible = unitedPixelBounds(visible, rect);
    }
    PixelBounds dirty;
    for (const auto &rect : group.recaptureRegion) {
        dirty = unitedPixelBounds(dirty, intersectedPixelBounds(rect, visible));
    }
    if (containsPixelBounds(dirty, visible)) {
        return std::nullopt;
    }
    // The copy may sample outside a member's root bounds. Include source damage there, and the
    // output of other backdrop effects whose filtered pixels can spread into this capture.
    const int outset = backdropSamplingOutset(geometry.scale);
    const PixelBounds sampled{
        visible.x - outset, visible.y - outset, visible.width + 2 * outset, visible.height + 2 * outset
    };
    for (const auto &rect : scene.damage().rects()) {
        dirty = unitedPixelBounds(dirty, intersectedPixelBounds(rect, sampled));
    }
    if (group.items.size() > 1 && group.mergedFilters.empty() && group.minimumBlurRadius == FLT_MAX &&
        !group.tracksLuma) {
        // Only earlier draws have supplied pixels to this root capture. An earlier effect
        // can read a later layer through a filter source or portal, within its own output.
        const NodeID captureNode = capturing.node;
        for (NodeID node = 0; node < captureNode; ++node) {
            const auto &item = scene.nodes()[node];
            if (item.hasIndirectBackdropInput() && scene.drawsVisibly(node)) {
                dirty = unitedPixelBounds(dirty, intersectedPixelBounds(scene.frameBounds(node), sampled));
            }
        }
    } else {
        for (const auto &record : scene.backdropUpdate()->records()) {
            if (record.recaptures && record.state->group.get() != &group &&
                scene.nodes()[record.node].hasFilters) {
                dirty = unitedPixelBounds(dirty, intersectedPixelBounds(scene.frameBounds(record.node), sampled));
            }
        }
    }
    if (isEmptyPixelBounds(dirty) || containsPixelBounds(dirty, visible)) {
        return std::nullopt;
    }
    const double scale = geometry.scale;
    // Include the bilinear/downsample footprint and the outer edge quads. Bounded captures can
    // replicate a boundary sample into a sixteen-texel strip beyond the valid pixels.
    const int halo = scale == 1 ? 0 : 1 + static_cast<int>(std::ceil(4 * scale));
    const int edge = geometry.edgesBounded && !geometry.edgesNormalized ? 18 : 0;
    const auto &rect = geometry.bufferRect;
    const auto bounds = exteriorOf(
        {dirty.x * scale - rect.x - halo - edge,
         dirty.y * scale - rect.y - halo - edge,
         dirty.width * scale + 2 * (halo + edge),
         dirty.height * scale + 2 * (halo + edge)}
    );
    const PixelBounds allocation{
        0, 0, static_cast<int32_t>(buffer.surfaceSize.width), static_cast<int32_t>(buffer.surfaceSize.height)
    };
    const auto clipped = intersectedPixelBounds(bounds, allocation);
    // Loading the old attachment for an almost complete rewrite adds tile traffic. Use the
    // original clear-and-copy path unless at least a quarter of the logical area is spared.
    const uint64_t fullArea = static_cast<uint64_t>(rect.width) * rect.height;
    const uint64_t updateArea = static_cast<uint64_t>(clipped.width) * clipped.height;
    if (isEmptyPixelBounds(clipped) || updateArea >= fullArea - fullArea / 4) {
        return std::nullopt;
    }
    return clipped;
}

} // namespace

// MARK: - Backdrop layers

ContentList FrameBuilder::renderBackdropLayer(
    size_t node,
    double effectiveOpacity,
    const RenderContext &context,
    FrameTraversalBackend &backend
) {
    const auto &layer = scene_.layers()[node];
    // A windowed backdrop that the target shows none of draws nothing: its window would be the
    // pixel beside the clip, captured and filtered for no shown pixel.
    const bool drawsMesh = scene_.nodes()[node].drawsBackdropMesh;
    if (windowsBackdrop(*layer, context)) {
        const auto visible = context.visibleBounds();
        const Rect covered = drawsMesh ? backdropMeshFrame(node, layerBounds(node).boundingBox, context.mapping)
                                       : context.mapping.apply(layerBounds(node).boundingBox);
        const auto shown = visible ? intersection(covered, *visible) : std::nullopt;
        if (visible && !(shown && shown->size.width > 0 && shown->size.height > 0)) {
            return {};
        }
    }
    if (const auto *backdrop = dynamic_cast<const BackdropLayer *>(layer.get()); backdrop && backdrop->inverseMeshed()) {
        // An inverse-meshed member captures the surfaces beneath its nearest meshed ancestor's group through
        // the group's matrix, and its buffer is resampled through the inverse of the subdivided mesh. Not built: it captures the group's surface as any other backdrop in the group does.
        for (auto ancestor = scene_.parentNode(node); ancestor != noNode; ancestor = scene_.parentNode(ancestor)) {
            if (scene_.composition().nodes[ancestor].meshed) {
                reportOnceForLayer(
                    layer,
                    LayerDiagnosticUnbuiltInverseMesh,
                    "is an inverse-meshed backdrop, whose capture through its group's inverse mesh is not built; it captures the group"
                );
                break;
            }
        }
    }
    bool failed = false;
    auto offscreen = prepareOffscreenLayer(context.instance, context, backend, failed);
    if (!offscreen) {
        return failed ? ContentList{renderStateEntry(layer, RenderState::Failed, colorEncoding())} : ContentList{};
    }
    std::optional<Rect> directVibrantChildFrame;
    std::vector<RoundedClip> directVibrantChildClips;
    if (scene_.nodes()[node].drawsVibrantCoverage) {
        // The filter's input surface: the layer's content and sublayers, rendered as a group. The vibrant matrix scales the mapped backdrop by its alpha; a layer whose subtree draws
        // nothing draws nothing.
        if (offscreen->children.empty()) {
            return {};
        }
        const auto &soleChild = *offscreen->children.front();
        if (offscreen->children.size() == 1 && canReuseDirectVibrantCoverage(soleChild)) {
            vibrantCoverage_[node] = offscreen->children.front();
            offscreen->children.clear();
        } else if (offscreen->children.size() == 1 &&
                   canFoldSolidVibrantCoverage(
                       soleChild,
                       *layer,
                       drawsMesh,
                       scene_.nodes()[node].hasMask,
                       scene_.nodes()[node].hasImageShadow,
                       scene_.composition().nodes[node].hasConsumers
                   )) {
            // Vibrant color matrix output is linear in source coverage alpha, so a sole solid
            // fill (with optional rounded clips) folds directly into the group's opacity and clip
            // without rendering an offscreen coverage texture.
            const double alpha = (*soleChild.solidColor)[3] * static_cast<double>(soleChild.opacity);
            if (!(alpha > 0.0)) {
                return {};
            }
            effectiveOpacity *= alpha;
            directVibrantChildFrame = soleChild.frame;
            directVibrantChildClips = soleChild.roundedClips;
            offscreen->children.clear();
        } else {
            Rect childrenUnion = nullRect();
            bool boundedChildren = true;
            for (const auto &child : offscreen->children) {
                if (!child || needsTransparentSource(child->compositingMode) || child->transparentSourceClip.has_value() ||
                    (child->deferredGroup && (child->deferredGroup->masksCorners || child->deferredGroup->projection.has_value() ||
                        child->deferredGroup->meshToList.has_value()))) {
                    boundedChildren = false;
                    break;
                }
                if (child->compositesInParent && (child->state == RenderState::Ready || child->state == RenderState::Failed) &&
                    child->encoding.kind == RenderContentKind::Color) {
                    childrenUnion = unionRects(childrenUnion, child->frame);
                }
            }
            const auto execution = backend.rasterExecution(*offscreen->childContext);
            const SurfaceRef surface = execution->acquireRasterSurface();
            if (!surface) {
                return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
            }
            execution->drawList(offscreen->children, surface, nullptr);
            auto coverageContent = chainContentForLayer(layer, surface, colorEncoding(), *offscreen->childContext, true);
            if (coverageContent && boundedChildren && !isNullRect(childrenUnion) &&
                childrenUnion.size.width > 0.0 && childrenUnion.size.height > 0.0) {
                const double scale = std::max(offscreen->childContext->renderScale, 1.0 / 64.0);
                const Rect standard = standardized(childrenUnion);
                const double x0 = std::floor(rectMinX(standard) * scale - 1.0) / scale;
                const double y0 = std::floor(rectMinY(standard) * scale - 1.0) / scale;
                const double x1 = std::ceil(rectMaxX(standard) * scale + 1.0) / scale;
                const double y1 = std::ceil(rectMaxY(standard) * scale + 1.0) / scale;
                const Rect padded{x0, y0, x1 - x0, y1 - y0};
                if (cropRenderContent(coverageContent->frame, coverageContent->atlasRect, cropBounds(padded))) {
                    coverageContent->sampleRect = coverageContent->atlasRect;
                }
            }
            vibrantCoverage_[node] = std::move(coverageContent);
            offscreen->children.clear();
        }
    }
    auto entry = barrierEntry(
        context.instance, true, offscreen->children, *offscreen->childContext, offscreen->raster, effectiveOpacity, context
    );
    if (directVibrantChildFrame) {
        const Point rasterOrigin = entry->deferredGroup->rasterRect.origin;
        const Rect childInParent = offsetRect(standardized(*directVibrantChildFrame), rasterOrigin.x, rasterOrigin.y);
        if (const auto existing = cropBounds(rectForProjectionBounds(entry->deferredGroup->clipRect))) {
            const auto clipped = intersection(*existing, childInParent);
            if (!clipped || !(clipped->size.width > 0.0) || !(clipped->size.height > 0.0)) {
                return {};
            }
            entry->deferredGroup->clipRect = {ProjectionBoundsKind::Finite, *clipped};
        } else {
            entry->deferredGroup->clipRect = {ProjectionBoundsKind::Finite, childInParent};
        }
        for (RoundedClip clip : directVibrantChildClips) {
            clip.center.x += directVibrantChildFrame->origin.x + rasterOrigin.x;
            clip.center.y += directVibrantChildFrame->origin.y + rasterOrigin.y;
            appendRoundedClip(*entry, clip);
        }
    }
    if (drawsMesh) {
        // The capture and the mesh draw place the layer through its transform. Its output clip is the
        // context's alone (`clipsToBoundsInOwnSpace`): the bounds clip, through the transform, is the mesh
        // draw's.
        entry->deferredGroup->meshToList = meshLayerToTarget(node, context.mapping);
    }
    if (scene_.nodes()[node].hasMask) {
        entry->deferredGroup->masked = true;
        entry->deferredGroup->maskContents = takeMaskContents(node);
    }
    return {entry};
}

// MARK: - Group buffers

BackdropBuffer *FrameBuilder::backdropBuffer(const DeferredGroup &member) const {
    const auto &state = scene_.backdropState(member.context.instance);
    if (!state || !state->group || !state->group->buffer || state->group->buffer->target != backdropTarget_) {
        return nullptr;
    }
    return state->group->buffer.get();
}

bool FrameBuilder::filtersBackdropInPlace(const DeferredGroup &member) const {
    const auto node = member.context.instance;
    const auto &state = scene_.backdropState(node);
    if (!state || !state->group || state->group->tracksLuma || !scene_.canCompositeBackdropFilter(node)) {
        return false;
    }
    for (const auto &item : state->group->items) {
        if (item.state == state.get()) {
            return item.inPlace;
        }
    }
    return false;
}

bool FrameBuilder::canSampleCaptureDirectly(const DeferredGroup &member) const {
    if (!filtersBackdropInPlace(member) || backdropGroupKeepsBuffer(member)) {
        return false;
    }
    const auto &state = scene_.backdropState(member.context.instance);
    return state && state->group && state->group->items.size() == 1;
}

bool FrameBuilder::drawsUpInPass(const DeferredGroup &member) const {
    const auto *buffer = backdropBuffer(member);
    const auto layer = member.layer.lock();
    const auto *update = scene_.backdropUpdate();
    if (!buffer || !layer || !update || !member.capturesBackdrop || member.projection || member.meshToList || !buffer->output ||
        buffer->capturedFrame != outputFrame() || groupDrawsChildren(member) ||
        layer->compositingMode() != CompositingMode::SourceOver) {
        return false;
    }
    // Its own chain, after the group's merged filters, has no node.
    return layerFilterChain(member.context.instance).empty();
}

bool FrameBuilder::backdropGroupKeepsBuffer(const DeferredGroup &member) const {
    const auto &state = scene_.backdropState(member.context.instance);
    const auto *update = scene_.backdropUpdate();
    if (!state || !state->group || !update) {
        return false;
    }
    const auto &group = *state->group;
    const auto *buffer = group.buffer.get();
    if (!buffer || buffer->target != backdropTarget_ || !buffer->output || !buffer->persistent ||
        group.keepsCaptureInDrawOrder || group.retainsSharedInput) {
        return false;
    }
    if (state->dueSeed != update->seed()) {
        return true;
    }
    return group.finalizeSeed == update->seed() && group.recaptureRegion.empty();
}

bool FrameBuilder::backdropGroupNeedsCapture(const DeferredGroup &member) const {
    const auto node = member.context.instance;
    const auto &state = scene_.backdropState(node);
    const auto *update = scene_.backdropUpdate();
    const std::shared_ptr<Layer> layer = member.layer.lock();
    const auto *backdrop = dynamic_cast<const BackdropLayer *>(layer.get());
    if (!state || !state->group || !update || !layer ||
        (!backdrop && (node >= scene_.nodes().size() || !scene_.nodes()[node].drawsVibrantCoverage))) {
        return false;
    }
    const auto &group = *state->group;
    const auto *buffer = group.buffer.get();
    const bool hasBuffer = buffer && buffer->target == backdropTarget_ && buffer->output &&
        (buffer->capturedFrame == outputFrame() || buffer->persistent);
    if (state->dueSeed != update->seed() && hasBuffer) {
        return false;
    }
    if (!(member.opacity > 0) || !scene_.drawsVisibly(node)) {
        return false;
    }
    if (backdrop && backdrop->captureOnly() && !backdrop->tracksLuma() && group.items.size() == 1) {
        return false;
    }
    if (group.finalizeSeed != update->seed()) {
        return false;
    }
    if (hasBuffer && buffer->persistent && group.recaptureRegion.empty()) {
        return false;
    }
    if (buffer && buffer->target == backdropTarget_ &&
        buffer->capturedSeed == update->seed() && buffer->capturedFrame == outputFrame()) {
        return false;
    }
    return true;
}

std::optional<PixelBounds> FrameBuilder::backdropCaptureReadBounds(
    const DeferredGroup &member,
    const CaptureTarget &capture,
    double renderScale
) const {
    const auto node = member.context.instance;
    const auto &state = scene_.backdropState(node);
    const std::shared_ptr<Layer> layer = member.layer.lock();
    if (!state || !state->group || !layer) {
        return std::nullopt;
    }
    const auto computed = computeMemberCapture(scene_, member, *state, *layer, capture, renderScale);
    if (!computed) {
        return std::nullopt;
    }
    PixelBounds bounds = unitedPixelBounds(
        exteriorOf(computed->geometry.deviceRect),
        exteriorOf(computed->geometry.unscaledRect)
    );
    const BackdropRegion region = captureCopyRegion(*state->group, *computed);
    for (const auto &rect : region) {
        bounds = unitedPixelBounds(bounds, rect);
    }
    if (isEmptyPixelBounds(bounds)) {
        return std::nullopt;
    }
    const Point texelOrigin = capture.texelOrigin();
    const float s = computed->geometry.scale;
    const int32_t pad = s >= 0.5f ? 1 : (s >= 0.25f ? 2 : 4);
    bounds.x = bounds.x - static_cast<int32_t>(std::floor(texelOrigin.x)) - pad;
    bounds.y = bounds.y - static_cast<int32_t>(std::floor(texelOrigin.y)) - pad;
    bounds.width += pad * 2;
    bounds.height += pad * 2;
    return bounds;
}

void FrameBuilder::releaseBackdropBuffers() {
    const auto *update = scene_.backdropUpdate();
    if (!update) {
        return;
    }
    for (const auto &record : update->records()) {
        if (!record.state || !record.state->group || !record.state->group->buffer) {
            continue;
        }
        auto *buffer = record.state->group->buffer.get();
        if (buffer->target != backdropTarget_ || buffer->persistent) {
            continue;
        }
        buffer->surface = nullptr;
        buffer->output = nullptr;
        buffer->chain.reset();
    }
}

void FrameBuilder::discardBackdropBuffers() {
    for (const auto &group : scene_.backdropLists().groups()) {
        if (group->buffer && group->buffer->target == backdropTarget_) {
            group->buffer.reset();
        }
    }
}

// MARK: - Capture

void FrameBuilder::captureBackdrop(const DeferredGroup &member, const CaptureTarget &capture, DrawListBackend &backend) {
    const auto node = member.context.instance;
    const auto &state = scene_.backdropState(node);
    const auto *update = scene_.backdropUpdate();
    const std::shared_ptr<Layer> layer = member.layer.lock();
    // A backdrop layer, or a layer drawing a vibrant colour matrix over its coverage, whose capture is
    // a group of its own (`vibrantMemberProperties`).
    const auto *backdrop = dynamic_cast<const BackdropLayer *>(layer.get());
    if (!state || !state->group || !update || !layer ||
        (!backdrop && !scene_.nodes()[node].drawsVibrantCoverage)) {
        return;
    }
    const RenderContext &context = backend.context();
    auto &group = *state->group;
    auto *buffer = group.buffer.get();
    // Reuse the existing retained buffer when the member is not due for recapture.
    const bool hasBuffer = buffer && buffer->target == backdropTarget_ && buffer->output &&
        (buffer->capturedFrame == outputFrame() || buffer->persistent);
    if (state->dueSeed != update->seed() && hasBuffer) {
        return;
    }
    // Zero-opacity or invisible members do not trigger a group capture; capture occurs at the first
    // visible member.
    if (!(member.opacity > 0) || !scene_.drawsVisibly(node)) {
        return;
    }
    // A capture-only member without `tracksLuma` alone in its group captures nothing.
    if (backdrop && backdrop->captureOnly() && !backdrop->tracksLuma() && group.items.size() == 1) {
        group.recaptureRegion.clear();
        return;
    }
    // Capture runs once per group and frame after the group has finalized.
    if (group.finalizeSeed != update->seed()) {
        return;
    }
    // A group untouched by damage keeps its retained buffer; recapture only covers the non-empty
    // recapture region, so existing filtered output and blur chains can be reused directly.
    if (hasBuffer && buffer->persistent && group.recaptureRegion.empty()) {
        return;
    }
    if (!buffer || buffer->target != backdropTarget_) {
        group.buffer = std::make_unique<BackdropBuffer>();
        buffer = group.buffer.get();
        buffer->target = backdropTarget_;
    }
    if (buffer->capturedSeed == update->seed() && buffer->capturedFrame == outputFrame()) {
        return;
    }
    buffer->capturedSeed = update->seed();
    buffer->capturedFrame = outputFrame();
    // Compute the member-to-destination buffer transform and capture clip geometry.
    const double renderScale = context.renderScale;
    const auto &mapping = member.layerMapping;
    const auto computed = computeMemberCapture(scene_, member, *state, *layer, capture, renderScale);
    if (!computed || !capture.surface) {
        group.buffer.reset();
        return;
    }
    const ProjectionMatrix &transform = computed->transform;
    const auto *geometry = &computed->geometry;
    // Copy pixels from the destination rendered so far over `source` with texel (0, 0) at its origin.
    const Point texelOrigin = capture.texelOrigin();
    const PixelBounds source = capture.groupSurface
        ? PixelBounds{capture.surfaceRect.minX, capture.surfaceRect.minY, capture.surfaceRect.maxX - capture.surfaceRect.minX,
              capture.surfaceRect.maxY - capture.surfaceRect.minY}
        : PixelBounds{(int32_t)texelOrigin.x, (int32_t)texelOrigin.y, (int32_t)capture.pixelSize.width,
              (int32_t)capture.pixelSize.height};
    // Select render or compute copy form based on backend capabilities and exclusions.
    const BackdropCopyForm form =
        backdropComputeExclusions(*geometry, source, backend.supportsImageBlocks()).form();
    BackdropRegion region = captureCopyRegion(group, *computed);
    const auto &sourceDescription = capture.surface->description();
    const Size sourceSize{
        static_cast<double>(sourceDescription.allocatedWidth),
        static_cast<double>(sourceDescription.allocatedHeight)
    };
    const auto extent = scene_.frameExtent();
    const bool sourceCoversRegion = !capture.groupSurface || std::all_of(region.begin(), region.end(), [&](const PixelBounds &rect) {
        return rect.x >= capture.surfaceRect.minX && rect.y >= capture.surfaceRect.minY &&
               rect.x + rect.width <= capture.surfaceRect.maxX && rect.y + rect.height <= capture.surfaceRect.maxY;
    });
    const bool frameSpace =
        capture.isFrameTarget && computed->ownSpace && sourceCoversRegion && capture.offset == Point{} &&
        capture.pixelSize == Size{static_cast<double>(extent.width), static_cast<double>(extent.height)} &&
        transform == group.items[geometry->capturingItem].transform;
    const bool compute = form == BackdropCopyForm::Compute;
    const auto changed =
        hasBuffer && frameSpace && !region.empty()
            ? recaptureBounds(
                  scene_, group, *geometry, region, sourceSize, sourceDescription.backendFormat, compute
              )
            : std::nullopt;
    const SurfaceRef retained = changed ? buffer->surface : nullptr;
    // Surfaces returned to the pool are immediately reusable. Keep the capture checked out of
    // the pool throughout an incremental write and its downstream filter passes.
    if (buffer->persistent) {
        if (!retained) {
            backend.returnFromPersistentUse(buffer->surface);
        }
        if (backendObject(buffer->output) != backendObject(buffer->surface)) {
            backend.returnFromPersistentUse(buffer->output);
        }
        if (buffer->chain) {
            backend.returnFromPersistentUse(buffer->chain->texture);
        }
    }
    buffer->surface = nullptr;
    buffer->output = nullptr;
    buffer->chain.reset();
    buffer->persistent = false;
    buffer->geometry = *geometry;
    // The buffer rect: the exterior of the capture rect times the scale, in double; the copy's positions are
    // float, so where s·x is whole in float only, the rect holds the copy's edge texel beyond that edge, and
    // the draw-up, clamped half a texel inside the rect, reads it.
    buffer->rect = geometry->bufferRect;
    buffer->scale = geometry->scale;
    buffer->outputScale = geometry->scale;
    buffer->outputRect = geometry->bufferRect;
    const size_t width = pooledTextureDimension(buffer->rect.width);
    const size_t height = pooledTextureDimension(buffer->rect.height);
    const SurfaceRef surface = retained ? retained : backend.acquireCaptureSurface(width, height, form);
    if (!surface) {
        return;
    }
    buffer->surface = surface;
    buffer->surfaceSize = {
        static_cast<double>(normalizedTextureDimension(buffer->rect.width)),
        static_cast<double>(normalizedTextureDimension(buffer->rect.height)),
    };
    buffer->capturingLayerID = state->layerID;
    buffer->capturingNode = node;
    buffer->sourceTextureSize = sourceSize;
    buffer->sourceFormat = sourceDescription.backendFormat;
    buffer->computeCopy = compute;
    const float s = geometry->scale;
    BackdropCopy copy;
    copy.form = form;
    copy.updateBounds = retained ? changed : std::nullopt;
    copy.source = capture.surface;
    copy.surface = surface;
    copy.filter = s != 1 ? ContentFilter::Linear : ContentFilter::Nearest;
    const size_t sourceWidth = sourceDescription.allocatedWidth;
    const size_t sourceHeight = sourceDescription.allocatedHeight;
    bool encodes = true;
    if (form == BackdropCopyForm::Compute) {
        const std::array<uint32_t, 2> destinationSize = {
            (uint32_t)buffer->surfaceSize.width, (uint32_t)buffer->surfaceSize.height
        };
        for (const auto &rect : region) {
            appendBackdropComputeQuads(
                rect,
                source,
                {(uint32_t)sourceWidth, (uint32_t)sourceHeight},
                geometry->scale,
                geometry->unscaledRect,
                {geometry->bufferRect.x, geometry->bufferRect.y},
                destinationSize,
                copy.records
            );
        }
        copy.clears = !copy.updateBounds;
        if (copy.updateBounds) {
            const auto &clip = *copy.updateBounds;
            for (auto &quad : copy.records) {
                auto &r = quad.region;
                r[0] = std::max(r[0], static_cast<uint32_t>(clip.x));
                r[1] = std::max(r[1], static_cast<uint32_t>(clip.y));
                r[2] = std::min(r[2], static_cast<uint32_t>(clip.x + clip.width));
                r[3] = std::min(r[3], static_cast<uint32_t>(clip.y + clip.height));
            }
            std::erase_if(copy.records, [](const auto &quad) {
                const auto &r = quad.region;
                return r[0] >= r[2] || r[1] >= r[3];
            });
        }
        const auto dispatch = backdropComputeDispatch(copy.records, copy.clears, destinationSize);
        if (dispatch) {
            copy.dispatch = *dispatch;
            copy.mode = backdropDownsampleMode(geometry->scale);
            copy.taps = backdropDownsampleTaps(copy.mode, geometry->scale);
        } else {
            encodes = false;
        }
    } else {
        std::vector<BackdropCopyQuad> quads;
        if (geometry->edgesBounded && !geometry->edgesNormalized) {
            // Replicate edges beyond the valid region within the capture rect before copying.
            const PixelBounds capture = exteriorOf(geometry->unscaledRect);
            std::vector<PixelBounds> valid;
            for (const auto &rect : region) {
                const int32_t x0 = std::max(rect.x, capture.x);
                const int32_t y0 = std::max(rect.y, capture.y);
                const int32_t x1 = std::min(rect.x + rect.width, capture.x + capture.width);
                const int32_t y1 = std::min(rect.y + rect.height, capture.y + capture.height);
                if (x1 > x0 && y1 > y0) {
                    valid.push_back({x0, y0, x1 - x0, y1 - y0});
                }
            }
            for (const auto &rect : region) {
                appendBackdropEdgeStrips(rect, valid, source, geometry->scale, quads);
            }
        }
        for (const auto &rect : region) {
            appendBackdropCopyQuads(rect, source, geometry->scale, geometry->unscaledRect, quads);
        }
        copy.mode = backdropDownsampleMode(s);
        // Positions on the buffer's grid less the buffer's origin, six vertices a quad.
        copy.vertices.reserve(quads.size() * 6);
        const float originX = (float)buffer->rect.x;
        const float originY = (float)buffer->rect.y;
        for (const auto &quad : quads) {
            const BackdropCopyVertex corners[4] = {
                {{quad.x0 - originX, quad.y0 - originY}, {quad.texcoords[0][0], quad.texcoords[0][1]}},
                {{quad.x1 - originX, quad.y0 - originY}, {quad.texcoords[1][0], quad.texcoords[1][1]}},
                {{quad.x1 - originX, quad.y1 - originY}, {quad.texcoords[2][0], quad.texcoords[2][1]}},
                {{quad.x0 - originX, quad.y1 - originY}, {quad.texcoords[3][0], quad.texcoords[3][1]}},
            };
            for (const int index : {0, 1, 2, 0, 2, 3}) {
                copy.vertices.push_back(corners[index]);
            }
        }
        copy.targetSize = {(float)surface->description().allocatedWidth, (float)surface->description().allocatedHeight};
        copy.sourceSize = {(float)sourceWidth, (float)sourceHeight};
        const auto taps = backdropDownsampleTaps(copy.mode, s);
        for (int index = 0; index < 4; ++index) {
            copy.offsets[index] = {taps.offsets[index][0], taps.offsets[index][1]};
            copy.weights[index] = copy.mode == BackdropDownsampleMode::SixteenTaps ? 1.0f / 16.0f : taps.weights[index];
        }
    }
    const auto written = copy.updateBounds.value_or(buffer->rect);
    copy.pixels = static_cast<uint64_t>(written.width) * written.height;
    if (encodes) {
        const AttributionScope attribution(recorder_, RenderPassReason::backdrop, layer.get());
        if (!backend.encodeBackdropCopy(copy)) {
            return;
        }
    }
    if (context.frameMetrics) {
        context.frameMetrics->backdropCaptures += 1;
        context.frameMetrics->partialBackdropCaptures += copy.updateBounds.has_value();
        context.frameMetrics->backdropCapturePixels += copy.pixels;
    }
    if (frameSpace) {
        buffer->captureRegion = std::move(region);
    } else {
        buffer->captureRegion.clear();
    }
    if (!copy.updateBounds || !group.mergedFilters.empty()) {
        buffer->memberRasters.clear();
    } else {
        std::erase_if(buffer->memberRasters, [&](const auto &entry) {
            return !isEmptyPixelBounds(intersectedPixelBounds(entry.second.input.texels, *copy.updateBounds));
        });
    }
    buffer->captureCount += 1;
    // Record completion of this member's capture.
    state->pending = false;
    state->lastCaptureTime = update->time();
    group.recaptureRegion.clear();
    buffer->output = buffer->surface;
    if (group.tracksLuma) {
        const AttributionScope lumaAttribution(recorder_, RenderPassReason::backdrop, layer.get());
        const auto &capturingTransform = group.items[geometry->capturingItem].transform;
        const auto toCapturingLayer = inverseClipProjection(capturingTransform);
        for (const auto &record : update->records()) {
            if (!record.state || record.state->group.get() != &group || record.node >= scene_.layers().size()) {
                continue;
            }
            const auto &recordLayer = scene_.layers()[record.node];
            const auto *recordBackdrop = dynamic_cast<const BackdropLayer *>(recordLayer.get());
            if (!recordBackdrop || !recordBackdrop->tracksLuma() || !recordBackdrop->hasLumaChangedHandler()) {
                continue;
            }
            const double lumaRate =
                std::max(static_cast<double>(static_cast<float>(recordBackdrop->lumaUpdateRate())) - 0.0005, 0.0);
            const double now = update->time();
            const bool subrectChanged = record.state->lastLumaSubrect != recordBackdrop->lumaSubrect();
            if (record.state->hasMeasuredLuma && !subrectChanged && lumaRate > 0.0 &&
                now >= record.state->lastLumaTime && now - record.state->lastLumaTime < lumaRate) {
                continue;
            }
            const PixelBounds valid = geometry->validRect();
            PixelBounds lumaRegion{valid.x - buffer->rect.x, valid.y - buffer->rect.y, valid.width, valid.height};
            const Rect &subrect = recordBackdrop->lumaSubrect();
            if (std::min(subrect.size.width, subrect.size.height) > 0) {
                Rect mapped = subrect;
                if (record.state.get() != state.get()) {
                    const auto foundItem = std::find_if(group.items.begin(), group.items.end(), [&](const auto &item) {
                        return item.state == record.state.get();
                    });
                    if (foundItem != group.items.end() && toCapturingLayer) {
                        const auto projected = projectedBounds(
                            {ProjectionBoundsKind::Finite, subrect},
                            multiply(*toCapturingLayer, foundItem->transform)
                        );
                        mapped = projected.kind == ProjectionBoundsKind::Finite ? projected.rect : Rect{};
                    } else {
                        mapped = Rect{};
                    }
                }
                const auto deviceSubrect = projectedBounds({ProjectionBoundsKind::Finite, mapped}, transform);
                Rect rect = deviceSubrect.kind == ProjectionBoundsKind::Finite ? deviceSubrect.rect : Rect{};
                bool scaleRect = true;
                if (geometry->displacementExtent[0] != 0 || geometry->displacementExtent[1] != 0) {
                    const double larger = std::max(rect.size.width, rect.size.height);
                    const double smaller = std::min(rect.size.width, rect.size.height);
                    if (larger < std::numeric_limits<double>::max() && smaller > 0) {
                        const double x0 = std::ceil(rect.origin.x);
                        const double y0 = std::ceil(rect.origin.y);
                        const double x1 = std::floor(rect.origin.x + rect.size.width);
                        const double y1 = std::floor(rect.origin.y + rect.size.height);
                        rect = {x0, y0, x1 - x0, y1 - y0};
                    }
                } else {
                    const PixelBounds rounded = rasterRoundRect(rect);
                    if (std::max(rounded.width, rounded.height) >= 0x3FFFFFFF) {
                        rect = infiniteRect();
                        scaleRect = false;
                    } else {
                        rect = {(double)rounded.x, (double)rounded.y, (double)rounded.width, (double)rounded.height};
                    }
                }
                if (scaleRect && s != 1.0f) {
                    const double factor = s;
                    if (rect.size.width < std::numeric_limits<double>::max()) {
                        rect.origin.x *= factor;
                        rect.size.width *= factor;
                    }
                    if (rect.size.height < std::numeric_limits<double>::max()) {
                        rect.origin.y *= factor;
                        rect.size.height *= factor;
                    }
                }
                const PixelBounds exterior = exteriorOf(rect);
                lumaRegion = {exterior.x - buffer->rect.x, exterior.y - buffer->rect.y, exterior.width, exterior.height};
            }
            const int32_t x0 = std::max<int32_t>(lumaRegion.x, 0);
            const int32_t y0 = std::max<int32_t>(lumaRegion.y, 0);
            const int32_t x1 = std::min<int32_t>(lumaRegion.x + lumaRegion.width, buffer->rect.width);
            const int32_t y1 = std::min<int32_t>(lumaRegion.y + lumaRegion.height, buffer->rect.height);
            if (x1 <= x0 || y1 <= y0) {
                continue;
            }
            lumaRegion = {x0, y0, x1 - x0, y1 - y0};
            record.state->hasMeasuredLuma = true;
            record.state->lastLumaTime = now;
            record.state->lastLumaSubrect = recordBackdrop->lumaSubrect();
            auto trackedLayer = std::static_pointer_cast<const BackdropLayer>(recordLayer);
            backend.encodeBackdropLumaMeasurement(surface, lumaRegion, [trackedLayer](float value) {
                const float luma = std::round(value * 64.0f) * 0.015625f;
                if (std::isfinite(luma) && luma >= 0.0f) {
                    trackedLayer->notifyLumaChanged(static_cast<double>(luma));
                }
            });
        }
    }
    const auto merged = prepareFilters(group.mergedFilters, FilterArray::BackgroundFilters);
    if (!merged.empty()) {
        // Over the buffer rect, the blur clipped to the valid shape.
        const auto &rect = buffer->rect;
        const double bufferRenderScale = renderScale * s;
        const double rectWidth = rect.width;
        const double rectHeight = rect.height;
        RenderContext bufferLayout = member.context;
        bufferLayout.frameMetrics = context.frameMetrics;
        bufferLayout.renderScale = bufferRenderScale;
        bufferLayout.targetSize = {rectWidth / bufferRenderScale, rectHeight / bufferRenderScale};
        bufferLayout.drawablePixelSize = {rectWidth, rectHeight};
        bufferLayout.mapping = {};
        // The rect's origin in the member's raster space: where the chain's space starts.
        const Point bufferOrigin = {
            rect.x / s / renderScale - capture.offset.x - rectMinX(member.rasterRect),
            rect.y / s / renderScale - capture.offset.y - rectMinY(member.rasterRect),
        };
        bufferLayout.filterOrigin = bufferOrigin;
        bufferLayout.filterBufferScale = s;
        auto content = std::make_shared<RenderContent>();
        content->layer = layer;
        content->surface = surface;
        content->frame = {0, 0, bufferLayout.targetSize.width, bufferLayout.targetSize.height};
        content->atlasRect = {0, 0, rectWidth / surface->description().allocatedWidth,
            rectHeight / surface->description().allocatedHeight};
        content->sampleRect = content->atlasRect;
        content->opacity = 1;
        content->encoding = colorEncoding();
        content->state = RenderState::Ready;
        content->sourceSurfaceSize = buffer->surfaceSize;
        const AttributionScope attribution(recorder_, RenderPassReason::backdrop, layer.get());
        const auto execution = backend.groupExecution(bufferLayout, nullptr, nullptr);
        // `reduces`: the first node may reduce its output when no merged filter displaces (a chromatic
        // aberration map, a displacement map or a glass filter).
        BackdropFiltering filtering;
        filtering.bufferRect = rect;
        filtering.validRect = geometry->validRect();
        filtering.edgesBounded = geometry->edgesBounded;
        // The buffer transform's x and y rows (column-major entries 0, 3, 6 and 1, 4, 7) times the buffer's scale.
        filtering.layerToBuffer = transform;
        for (const size_t index : {0, 1, 3, 4, 6, 7}) {
            filtering.layerToBuffer[index] *= s;
        }
        filtering.reducesFirst = std::none_of(group.mergedFilters.begin(), group.mergedFilters.end(), [](const auto &filter) {
            return dynamic_cast<const DisplacementMapFilter *>(filter.get()) || dynamic_cast<const GlassBackgroundFilter *>(filter.get()) ||
                dynamic_cast<const GlassForegroundFilter *>(filter.get());
        });
        const auto filtered = renderFilterNodes(merged, layer, content, *execution, bufferOrigin, false, &filtering);
        if (!filtered || !filtered->surface) {
            buffer->output = nullptr;
            return;
        }
        buffer->output = filtered->surface;
        if (filtering.reducedOutput && backendObject(filtering.reducedOutput) == backendObject(filtered->surface)) {
            buffer->outputScale = s * filtering.finalScale;
            buffer->outputRect = filtering.outputRect;
        }
        // A sequence of local edits needs the unfiltered texels for the next update. A whole
        // capture can release that intermediate as soon as filtering finishes.
        if (!changed && backendObject(buffer->output) != backendObject(surface)) {
            backend.releaseSurface(surface);
            buffer->surface = nullptr;
        }
    }
    // Output texel (u, v) is the capturing destination's pixel ((u + x) / s', (v + y) / s'), (x, y) the output
    // rect's origin and s' the output scale; through
    // the buffer transform's inverse to the capturing member's layer and its transform to the
    // update's pixels.
    {
        const auto inverse = inverseClipProjection(transform);
        const auto &core = group.items[geometry->capturingItem].transform;
        const double os = buffer->outputScale;
        const ProjectionMatrix fromTexel = {1 / os, 0, 0, 0, 1 / os, 0, buffer->outputRect.x / os, buffer->outputRect.y / os, 1};
        buffer->updateFromTexel = inverse ? multiply(core, multiply(*inverse, fromTexel)) : fromTexel;
    }
    if (group.maximumBlurRadius > 0) {
        const double k = renderScale * std::max(mapping.scaleX, mapping.scaleY) * s;
        const double smallest = group.minimumBlurRadius == FLT_MAX ? group.maximumBlurRadius : group.minimumBlurRadius;
        // The chain over the output rect, aligned on its grid: the frame's origin lies at the rect's.
        VariableBlurChainRequest request;
        request.frameMaxX = (float)buffer->outputRect.width;
        request.frameMaxY = (float)buffer->outputRect.height;
        request.side = std::max(request.frameMaxX, request.frameMaxY);
        request.anchorX = buffer->outputRect.x;
        request.anchorY = buffer->outputRect.y;
        request.alignmentCap = group.drawsBlurFill ? kVariableBlurAlignmentLevels - 1 : kVariableBlurAlignmentLevels;
        request.largest = group.maximumBlurRadius * k;
        request.smallest = smallest * k;
        const auto layout = variableBlurChain(request);
        buffer->chain = layout ? backend.prepareGlassChain(buffer->output, buffer->outputRect, *layout) : std::nullopt;
    }
    if (buffer->surface && !retained) {
        backend.retainForPersistentUse(buffer->surface);
    }
    if (backendObject(buffer->output) != backendObject(buffer->surface)) {
        backend.retainForPersistentUse(buffer->output);
    }
    if (buffer->chain) {
        backend.retainForPersistentUse(buffer->chain->texture);
    }
    buffer->persistent = true;
}

// MARK: - Vibrant coverage

bool FrameBuilder::readsLocalDestination(const DeferredGroup &group) const {
    const auto node = group.context.instance;
    if (!group.capturesBackdrop || node >= scene_.nodes().size() ||
        !scene_.nodes()[node].drawsVibrantCoverage) {
        return false;
    }
    const auto layer = group.layer.lock();
    const auto *filter = layer ? vibrantCoverageFilter(*layer) : nullptr;
    return filter && !filter->backdropAware();
}

bool FrameBuilder::readsBackdropThroughSurfaces(const DeferredGroup &group) const {
    const auto node = group.context.instance;
    if (!group.capturesBackdrop || node >= scene_.nodes().size() ||
        !scene_.nodes()[node].drawsVibrantCoverage) {
        return false;
    }
    const auto layer = group.layer.lock();
    const auto *filter = layer ? vibrantCoverageFilter(*layer) : nullptr;
    return filter && filter->backdropAware();
}

std::optional<Rect> FrameBuilder::vibrantCoverageBoundsInList(const DeferredGroup &group) const {
    const size_t node = group.context.instance;
    if (!group.capturesBackdrop || group.projection || group.meshToList || group.masked || groupDrawsChildren(group)) {
        return std::nullopt;
    }
    if (node >= scene_.nodes().size() || !scene_.nodes()[node].drawsVibrantCoverage || scene_.nodes()[node].hasImageShadow) {
        return std::nullopt;
    }
    if (node < scene_.composition().nodes.size() && scene_.composition().nodes[node].hasConsumers) {
        return std::nullopt;
    }
    const auto layer = group.layer.lock();
    if (!layer || layer->compositingMode() != CompositingMode::SourceOver) {
        return std::nullopt;
    }
    const auto found = vibrantCoverage_.find(node);
    if (found == vibrantCoverage_.end() || !found->second) {
        return std::nullopt;
    }
    const auto &chain = layerFilterChain(node);
    if (chain.nodes.size() != 1 || !dynamic_cast<const VibrantColorMatrixFilter *>(chain.nodes[0].filter.get())) {
        return std::nullopt;
    }
    const Rect &covFrame = found->second->frame;
    if (isNullRect(covFrame) || !(covFrame.size.width > 0.0) || !(covFrame.size.height > 0.0)) {
        return std::nullopt;
    }
    const double pad = 1.0 / std::max(group.context.renderScale, 1.0 / 64.0);
    Rect inList = offsetRect(insetRect(standardized(covFrame), -pad, -pad), group.rasterRect.origin.x, group.rasterRect.origin.y);
    if (const auto rasterClip = cropBounds(group.rasterRect)) {
        const auto clipped = intersection(inList, *rasterClip);
        if (!clipped || !(clipped->size.width > 0.0) || !(clipped->size.height > 0.0)) {
            return std::nullopt;
        }
        inList = *clipped;
    }
    if (const auto projClip = cropBounds(rectForProjectionBounds(group.clipRect))) {
        const auto clipped = intersection(inList, *projClip);
        if (!clipped || !(clipped->size.width > 0.0) || !(clipped->size.height > 0.0)) {
            return std::nullopt;
        }
        inList = *clipped;
    }
    return inList;
}

// MARK: - Deferred groups

std::shared_ptr<RenderContent> FrameBuilder::drawDeferredGroup(
    const std::shared_ptr<DeferredGroup> &group,
    const CaptureTarget *capture,
    const SurfaceRef &target,
    bool allowsTargetComposition,
    DrawListBackend &backend
) {
    const std::shared_ptr<Layer> layer = group->layer.lock();
    if (!layer) {
        return nullptr;
    }
    if (group->projection) {
        backend.endPass();
        const auto projection = backend.projection();
        return drawDeferredProjection(*group, capture, *projection);
    }
    const auto node = group->context.instance;
    RenderPassReason reason = group->capturesBackdrop ? RenderPassReason::backdrop : scene_.passReason(node);
    if (reason == RenderPassReason::unattributed) {
        reason = RenderPassReason::deferredGroup;
    }
    const AttributionScope attribution(recorder_, reason, layer.get());
    const RenderContext &context = backend.context();
    // The group draws in the context it was laid out in, on the list's execution state.
    RenderContext groupLayout = group->context;
    const double renderScale = context.renderScale;
    const Rect &rasterRect = group->rasterRect;
    const auto &children = group->children;
    const bool drawsChildren = groupDrawsChildren(*group);
    const bool samplesDestination = allowsTargetComposition && !drawsChildren && group->capturesBackdrop &&
                                    !group->meshToList && !group->masked && filtersBackdropInPlace(*group);
    const bool directComposition = samplesDestination && capture &&
                                   backendObject(capture->surface) == backendObject(target) &&
                                   backend.supportsProgrammableBlending();
    const bool inPass = allowsTargetComposition && !samplesDestination && !group->masked && drawsUpInPass(*group);
    if (!directComposition && !inPass) {
        backend.endPass();
    }

    std::shared_ptr<RenderContent> result = nullptr;
    std::optional<RoundedClip> drawUpClip;
    if (group->capturesBackdrop && !group->meshToList && !layer->clipToBounds()) {
        drawUpClip = roundedBoundsClip(*layer, group->context.mapping);
    }
    // Where the filter chain runs: the group's raster, or a scaled buffer, whose space starts at
    // `chainOrigin` in the raster's.
    std::optional<RenderContext> chainLayout;
    std::optional<BackdropFiltering> memberFiltering;
    bool drawsSharedMember = false;
    Point chainOrigin{};
    // The backdrop chain a glass reading the group's buffer output reads.
    const BackdropChain *backdropChain = nullptr;
    SurfaceRef backdropChainSource;
    FilterChain chain = group->chain;
    if (group->capturesBackdrop) {
        if (!capture) {
            reportOnceForLayer(
                layer,
                LayerDiagnosticBackdropNoTarget,
                "is a backdrop layer with no target to capture from (under a transformed ancestor or a source layer); it draws nothing"
            );
            return nullptr;
        }
        std::shared_ptr<RenderContent> captured = nullptr;
        double scale = 1;
        if (samplesDestination) {
            // In place: sample directly from the destination surface under the layer.
            const auto region = fullCaptureRegion(*group, *capture, renderScale);
            if (!region) {
                return nullptr;
            }
            const size_t captureWidth = capture->surface ? capture->surface->description().allocatedWidth : 0;
            const size_t captureHeight = capture->surface ? capture->surface->description().allocatedHeight : 0;
            captured = std::make_shared<RenderContent>();
            captured->layer = layer;
            captured->surface = capture->surface;
            captured->frame = {(*region)[0] / renderScale - capture->offset.x - rectMinX(rasterRect),
                (*region)[1] / renderScale - capture->offset.y - rectMinY(rasterRect),
                ((*region)[2] - (*region)[0]) / renderScale, ((*region)[3] - (*region)[1]) / renderScale};
            captured->opacity = 1.0;
            const Point texel = capture->texelOrigin();
            captured->atlasRect = {((*region)[0] - texel.x) / (double)captureWidth, ((*region)[1] - texel.y) / (double)captureHeight,
                ((*region)[2] - (*region)[0]) / (double)captureWidth, ((*region)[3] - (*region)[1]) / (double)captureHeight};
            captured->sampleRect = captured->atlasRect;
            captured->encoding = colorEncoding();
            captured->state = RenderState::Ready;
            if (directComposition) {
                groupLayout.groupSurface = context.groupSurface;
                groupLayout.groupSurfaceOrigin = context.groupSurfaceOrigin;
                groupLayout.groupSurfaceDestinationSize = context.groupSurfaceDestinationSize;
                // The entry's clips in the target's texels: the list draws at no translation, and a
                // capture surface keeps the destination's pixel space at minus its origin.
                groupLayout.compositeClips.clear();
                groupLayout.compositeClipScale = renderScale;
                for (auto clip : group->compositeClips) {
                    clip.center = {clip.center.x * renderScale - texel.x, clip.center.y * renderScale - texel.y};
                    groupLayout.compositeClips.push_back(clip);
                }
                // The layer's own rounded bounds clip, which the materialized stage takes on its
                // composite (`appendRoundedClip` on its entry).
                const auto listMapping = group->context.mapping.offsetBy({rasterRect.origin.x, rasterRect.origin.y});
                auto own = roundedClipOfLayer(*layer, listMapping);
                if (!own && drawUpClip) {
                    // The draw-up's rounded shape of a layer that does not clip (above).
                    own = roundedBoundsClip(*layer, listMapping);
                }
                if (own) {
                    own->center = {own->center.x * renderScale - texel.x, own->center.y * renderScale - texel.y};
                    groupLayout.compositeClips.push_back(*own);
                }
                const auto filter = layer->filters().front();
                bool failed = false;
                const auto inputs = inputsForFilter(filter, layer, captured, failed, groupLayout);
                // Only the vibrant colour matrix composites in place; any other stage takes the buffer's route.
                const auto *vibrant = dynamic_cast<const VibrantColorMatrixFilter *>(filter.get());
                auto &gate = pointwiseFilterGates_[(size_t)PointwiseFilterKind::vibrantColorMatrix];
                const auto draw = vibrant && !failed ? vibrantColorMatrixCompositeDraw(*vibrant, inputs, groupLayout, gate) : std::nullopt;
                if (draw && backend.compositeVibrantColorMatrix(*draw, *group, groupLayout)) {
                    gate.reset();
                    if (context.frameMetrics) {
                        context.frameMetrics->inPlaceBackdropStages += 1;
                        context.frameMetrics->filterApplications += 1;
                    }
                    return nullptr;
                }
            }
        } else {
            // The draw-up: the buffer's output,
            // texel (0, 0) at the buffer rect's origin, each texel covering 1 / s destination pixels.
            const auto *backdrop = dynamic_cast<const BackdropLayer *>(layer.get());
            auto *buffer = backdropBuffer(*group);
            if (!buffer || !buffer->output || (backdrop && !backdrop->hasBackground())) {
                return nullptr;
            }
            if (group->meshToList) {
                // A lone backdrop's mesh: the buffer drawn through the mesh instead of drawn up,
                // into a surface over the raster at the target's scale.
                backend.endPass();
                captured = drawBackdropMesh(*group, *capture, *buffer, backend);
                if (!captured) {
                    return nullptr;
                }
            } else {
                scale = buffer->outputScale;
                const auto &rect = buffer->outputRect;
                Rect frame = {rect.x / scale / renderScale - capture->offset.x - rectMinX(rasterRect),
                    rect.y / scale / renderScale - capture->offset.y - rectMinY(rasterRect),
                    rect.width / scale / renderScale, rect.height / scale / renderScale};
                const auto &state = scene_.backdropState(node);
                const auto item = state && state->group
                    ? std::find_if(state->group->items.begin(), state->group->items.end(), [&](const auto &candidate) {
                          return candidate.state == state.get();
                      })
                    : std::vector<BackdropGroup::Item>::const_iterator{};
                if (state && state->group && item != state->group->items.end()) {
                    if (const auto toLayer = inverseClipProjection(item->transform)) {
                        const auto toMember = multiply(*toLayer, buffer->updateFromTexel);
                        const auto mapped =
                            projectedBounds({ProjectionBoundsKind::Finite, {0, 0, (double)rect.width, (double)rect.height}}, toMember);
                        if (mapped.kind == ProjectionBoundsKind::Finite) {
                            const auto listRect = group->layerMapping.apply(mapped.rect);
                            frame = {listRect.origin.x - rectMinX(rasterRect), listRect.origin.y - rectMinY(rasterRect),
                                listRect.size.width, listRect.size.height};
                        }
                    }
                }
                captured = std::make_shared<RenderContent>();
                captured->layer = layer;
                captured->surface = buffer->output;
                captured->frame = frame;
                captured->opacity = 1.0;
                const auto &output = buffer->output->description();
                captured->atlasRect = {0, 0, rect.width / (double)output.allocatedWidth, rect.height / (double)output.allocatedHeight};
                captured->sampleRect = captured->atlasRect;
                captured->encoding = colorEncoding();
                captured->state = RenderState::Ready;
                captured->sourceSurfaceSize = buffer->surfaceSize;
                if (backdrop && state && state->group && state->group->items.size() > 1 &&
                    state->group->mergedFilters.size() < layer->filters().size() &&
                    item != state->group->items.end()) {
                    // Local filters need the member's input frame. A completed group filter is
                    // drawn directly, with its sampling footprint extending across member edges.
                    const auto memberRect = group->layerMapping.apply(item->rect);
                    const auto clip = offsetRect(memberRect, -rectMinX(rasterRect), -rectMinY(rasterRect));
                    if (!cropRenderContent(captured->frame, captured->atlasRect, clip)) {
                        return nullptr;
                    }
                    captured->sampleRect = captured->atlasRect;
                    drawsSharedMember = true;
                }
            }
            // The member's own filters: its layer's after the group's merged prefix.
            chain = layerFilterChain(node);
            backdropChain = buffer->chain ? &*buffer->chain : nullptr;
            backdropChainSource = buffer->output;
        }
        if (backend.hasOpenPass() && !inPass) {
            backend.endPass();
        }
        if (drawsChildren || layer->compositingMode() != CompositingMode::SourceOver || (drawUpClip && !chain.empty())) {
            // Sublayers over the draw-up, or the rounded draw-up under the layer's own filters, in a raster
            // texture spanning exactly what the buffer supplied.
            if (drawUpClip) {
                captured = std::make_shared<RenderContent>(*captured);
                appendRoundedClip(*captured, *drawUpClip);
                drawUpClip.reset();
            }
            const Rect frame = captured->frame;
            const double minXPx = std::floor(rectMinX(frame) * renderScale), minYPx = std::floor(rectMinY(frame) * renderScale);
            const double width = std::ceil(rectMaxX(frame) * renderScale) - minXPx;
            const double height = std::ceil(rectMaxY(frame) * renderScale) - minYPx;
            const SurfaceRef surface = backend.acquireDrawableSurface((size_t)width, (size_t)height);
            if (!surface) {
                return nullptr;
            }
            ContentList parts = {captured};
            parts.insert(parts.end(), children.begin(), children.end());
            CaptureTarget inner = *capture;
            inner.offset = Point{capture->offset.x + rectMinX(rasterRect), capture->offset.y + rectMinY(rasterRect)};
            if (layer->isolatesCompositing()) {
                inner = {surface, Size{width, height}, Point{-minXPx / renderScale, -minYPx / renderScale}};
            }
            DrawListRequest request;
            request.contents = &parts;
            request.target = surface;
            request.capture = &inner;
            request.translation = {-minXPx / renderScale, -minYPx / renderScale};
            backend.drawGroupList(request, groupLayout, backdropChain, backdropChainSource);
            result = std::make_shared<RenderContent>();
            result->layer = layer;
            result->surface = surface;
            result->pooled = true;
            result->frame = {minXPx / renderScale, minYPx / renderScale, width / renderScale, height / renderScale};
            result->opacity = 1.0;
            result->atlasRect = {0, 0, width / (double)surface->description().allocatedWidth,
                height / (double)surface->description().allocatedHeight};
            result->sampleRect = result->atlasRect;
            result->encoding = colorEncoding();
            result->state = RenderState::Ready;
            result->sourceSurfaceSize = captured->sourceSurfaceSize;
        } else {
            result = captured;
            // For a downscaled buffer, glass draws in destination space reading through the source
            // scale, while other filters run in buffer space with radii scaled accordingly.
            const bool drawsAtTargetScale = std::any_of(chain.nodes.begin(), chain.nodes.end(), [](const auto &chainNode) {
                return dynamic_cast<const GlassBackgroundFilter *>(chainNode.filter.get()) != nullptr;
            });
            if (scale < 1 && !chain.empty() && !drawsAtTargetScale) {
                chainOrigin = captured->frame.origin;
                const Size size = captured->frame.size;
                chainLayout = groupLayout;
                chainLayout->renderScale = renderScale * scale;
                chainLayout->targetSize = {size.width, size.height};
                chainLayout->drawablePixelSize = {std::round(size.width * renderScale * scale), std::round(size.height * renderScale * scale)};
                chainLayout->filterOrigin = chainOrigin;
                chainLayout->filterBufferScale = scale;
                result = std::make_shared<RenderContent>(*captured);
                result->frame = {0, 0, size.width, size.height};
                if (drawsSharedMember && filtersMemberOnCaptureGrid(chain)) {
                    auto &filtering = memberFiltering.emplace();
                    const Size pixels = chainLayout->drawablePixelSize;
                    const double rate = chainLayout->renderScale;
                    const int32_t bufW = static_cast<int32_t>(pixels.width);
                    const int32_t bufH = static_cast<int32_t>(pixels.height);
                    filtering.bufferRect = {0, 0, bufW, bufH};
                    filtering.validRect = filtering.bufferRect;
                    const auto &mapping = groupLayout.mapping;
                    filtering.layerToBuffer = {
                        rate * mapping.scaleX, 0, 0, 0, rate * mapping.scaleY, 0,
                        rate * (mapping.mapX(0) - chainOrigin.x), rate * (mapping.mapY(0) - chainOrigin.y), 1
                    };
                    filtering.reducesFirst = true;
                }
            }
        }
    } else {
        const SurfaceRef surface = backend.acquireDrawableSurface(
            (size_t)groupLayout.drawablePixelSize.width, (size_t)groupLayout.drawablePixelSize.height
        );
        if (!surface) {
            return nullptr;
        }
        CaptureTarget inner;
        if (capture) {
            inner = *capture;
            inner.offset = Point{capture->offset.x + rectMinX(rasterRect), capture->offset.y + rectMinY(rasterRect)};
        }
        if (layer->isolatesCompositing()) {
            inner = {surface, Size{groupLayout.drawablePixelSize.width, groupLayout.drawablePixelSize.height}, Point{}};
        }
        // Ordinary opacity/clipping groups retain earlier children in the
        // backdrop; moving them offscreen must not erase preceding draws.
        // Explicit filters and source-output consumers retain their enclosing
        // capture boundary. Portals replay against the destination instead.
        const bool capturesPreviousContents = dynamic_cast<const PortalLayer *>(layer.get()) != nullptr ||
            (group->chain.empty() && !scene_.composition().nodes[node].hasConsumers && !layer->isolatesCompositing());
        DrawListRequest request;
        request.contents = &children;
        request.target = surface;
        request.capture = (capture || layer->isolatesCompositing()) ? &inner : nullptr;
        request.capturesPreviousContents = capturesPreviousContents;
        backend.drawGroupList(request, groupLayout, backdropChain, backdropChainSource);
        // A surface from the pool is never the backend's shared transparent placeholder.
        result = chainContentForLayer(layer, surface, colorEncoding(), groupLayout, true);
    }
    if (!result) {
        return nullptr;
    }

    // An image shadow requires its layer's rendered surface as input, so the filter chain's last node
    // must materialize a surface. A backdrop layer's image shadow is unsupported and skipped.
    const bool imageShadow = scene_.nodes()[node].hasImageShadow;
    if (imageShadow && group->capturesBackdrop) {
        shadowDiagnostics_.report(
            DiagnosticLevel::Error, "Shadow", "a backdrop layer's image shadow is not built; drawn without it"
        );
    }
    const bool drawsShadow = imageShadow && !group->capturesBackdrop;
    std::optional<RasterCacheKey> memberKey;
    if (memberFiltering && rasterCacheEnabled_ && !drawsChildren && !group->masked && !imageShadow &&
        scene_.instances(*layer).size() == 1) {
        const auto &state = scene_.backdropState(node);
        auto &buffer = *state->group->buffer;
        const auto &filters = layer->filters();
        if (state->group->mergedFilters.empty() && !buffer.captureRegion.empty() &&
            !static_cast<const BackdropLayer &>(*layer).disableFilterCache() &&
            std::all_of(filters.begin(), filters.end(), [](const auto &filter) {
                return filter->allowsRasterCaching() && filter->sourceLayers().empty();
            })) {
            const auto &surface = result->surface->description();
            const Rect uv = result->atlasRect;
            // The curve samples this window with linear interpolation. Its materialized
            // output supplies the following blur, including all of its taps.
            const auto texels = exteriorOf({uv.origin.x * surface.allocatedWidth,
                                            uv.origin.y * surface.allocatedHeight,
                                            uv.size.width * surface.allocatedWidth,
                                            uv.size.height * surface.allocatedHeight})
                                    .grownByAPixel();
            const BackdropBuffer::MemberInput input{
                texels,
                uv,
                result->frame,
                chainOrigin,
                memberFiltering->layerToBuffer,
                chainLayout->targetMapping,
                chainLayout->renderScale,
                chainLayout->tint,
                chainLayout->opacity
            };
            auto [entry, inserted] = buffer.memberRasters.try_emplace(layer->renderID());
            if (inserted || entry->second.input != input) {
                entry->second = {input, ++backdropRasterVersion_};
            }
            memberKey = RasterCacheKey{
                layer->rasterRevision(), {}, chainLayout->renderScale, 0, std::nullopt, entry->second.version
            };
        }
    }
    const auto cached = memberKey ? rasterCache_.find(layer, *memberKey) : nullptr;
    if (cached) {
        result = std::make_shared<RenderContent>(*cached);
    } else {
        // Combining a mask requires its input as a surface, so the last node renders into one.
        const auto execution = backend.groupExecution(
            chainLayout ? *chainLayout : groupLayout, backdropChain, backdropChainSource
        );
        result = renderFilterNodes(
            chain,
            layer,
            result,
            *execution,
            chainOrigin,
            compositesFilterResultOnly(node) && !drawsShadow && !group->masked,
            memberFiltering ? &*memberFiltering : nullptr
        );
        if (memberKey && result && result->pooled && result->surface) {
            rasterCache_.store(
                layer,
                *memberKey,
                backend.allocatedBytes(result->surface),
                [&]() -> std::shared_ptr<RenderContent> {
                    backend.retainForPersistentUse(result->surface);
                    if (result->surface->description().lifetime != SurfaceLifetime::persistent) {
                        return nullptr;
                    }
                    result->pooled = false;
                    return std::make_shared<RenderContent>(*result);
                }
            );
        }
    }
    if (!result) {
        return nullptr;
    }
    if (chainOrigin.x != 0 || chainOrigin.y != 0) {
        // The chain's result, back in the raster's space.
        result = std::make_shared<RenderContent>(*result);
        result->frame.origin.x += chainOrigin.x;
        result->frame.origin.y += chainOrigin.y;
    }
    group->result = result;
    {
        const auto execution = backend.groupExecution(groupLayout, backdropChain, backdropChainSource);
        publishLayerOutput(node, result, groupLayout, [&execution](const OutputCopy &copy) {
            return execution->copyOutput(copy);
        });
    }
    std::optional<Rect> entryClip = cropBounds(rectForProjectionBounds(group->clipRect));
    if (const auto vibrantBounds = vibrantCoverageBoundsInList(*group)) {
        entryClip = entryClip ? intersection(*entryClip, *vibrantBounds) : vibrantBounds;
    }
    auto entry = entryCompositing(
        result, layer, cropBounds(rasterRect), entryClip, group->opacity, group->tint, {},
        std::nullopt
    );
    // The mask over the part of the raster `coverage` (in the list's points), drawn in the group's raster
    // context, placed as the entry is (`renderOffscreenLayer` does the same for a group drawn when traversed).
    const auto applyMask = [&](RenderContent &target, const Rect &coverage) {
        bool failed = false;
        const Rect local = offsetRect(coverage, -rasterRect.origin.x, -rasterRect.origin.y);
        auto mask = drawLayerMask(node, group->maskContents, group->context, local, [&backend](const RenderContext &maskContext) {
            return backend.groupExecution(maskContext, nullptr, nullptr);
        }, failed);
        if (failed) {
            return false;
        }
        if (mask) {
            mask->frame = offsetRect(mask->frame, -local.origin.x, -local.origin.y);
            mask = entryCompositing(mask, layer, cropBounds(coverage), cropBounds(rectForProjectionBounds(group->clipRect)), 1,
                {1, 1, 1}, {}, std::nullopt);
        }
        if (group->deferredMask) {
            // A projection or a mesh draws this group in its layer's space and combines the mask after the
            // layer's transform (`FrameBuilder::splitLayerMask`).
            group->deferredMask->mask = mask;
            return true;
        }
        return applyLayerMask(target, mask.get(), layer->invertsMask());
    };
    if (entry && group->masked && !drawsShadow && !applyMask(*entry, rasterRect)) {
        entry = nullptr;
    }
    if (entry && !(group->masked && drawsShadow)) {
        appendRoundedClip(*entry, *layer, group->context.mapping.offsetBy({rasterRect.origin.x, rasterRect.origin.y}));
        // The draw-up's rounded shape, where the entry is the draw-up itself (no sublayer, no own filter).
        if (drawUpClip && entry->encoding.kind == RenderContentKind::Color) {
            if (const auto clip = roundedBoundsClip(*layer, group->context.mapping.offsetBy({rasterRect.origin.x, rasterRect.origin.y}))) {
                appendRoundedClip(*entry, *clip);
            }
        }
    }
    group->shadow = nullptr;
    // A masked layer with an image shadow is masked once the shadow is drawn, with the shadow when they group.
    bool maskPending = group->masked && drawsShadow;
    if (drawsShadow && result->surface) {
        // Draw the image shadow into the destination, then composite the layer over it from the same
        // surface after earlier backdrops have been captured.
        const auto execution = backend.groupExecution(groupLayout, backdropChain, backdropChainSource);
        const auto clip = cropBounds(rectForProjectionBounds(group->clipRect));
        const auto domain = invertedImageShadowDomain(*layer, context, clip);
        Rect shadowRect;
        if (const auto shadow = imageShadowContent(layer, *result, *execution, rasterRect, domain, shadowRect)) {
            Rect groupRect;
            // A mask applies to the shadow and the layer together: they are grouped first.
            const auto grouped = group->opacity != 1 || group->tint != std::array<float, 3>{1, 1, 1} || group->masked
                ? imageShadowGroup(layer, result, shadow, shadowRect, rasterRect, groupLayout,
                      [&](const RenderContext &layout) {
                          return backend.groupExecution(layout, nullptr, nullptr);
                      },
                      groupRect)
                : nullptr;
            if (grouped) {
                // The shadow is in the group's surface: one entry takes the layer's colour.
                entry = entryCompositing(grouped, layer, cropBounds(groupRect), clip, group->opacity, group->tint, {}, std::nullopt);
                if (entry && group->masked && !applyMask(*entry, groupRect)) {
                    entry = nullptr;
                }
                maskPending = false;
            } else {
                group->shadow = entryCompositing(shadow, layer, cropBounds(shadowRect), clip, group->opacity, group->tint, {}, std::nullopt);
                group->shadowAfter = layer->invertsShadow();
            }
        }
    }
    if (maskPending && entry) {
        // No shadow was drawn, or it could not be grouped: the layer alone is masked.
        if (applyMask(*entry, rasterRect)) {
            appendRoundedClip(*entry, *layer, group->context.mapping.offsetBy({rasterRect.origin.x, rasterRect.origin.y}));
        } else {
            entry = nullptr;
        }
    }
    if (scene_.composition().nodes[node].hasConsumers && entry) {
        sourceResults_[node] = entry;
    }
    if (backendObject(result->surface) == backendObject(target)) {
        return nullptr;
    }
    return entry;
}

std::optional<FrameBuilder::PreparedVibrantGroup> FrameBuilder::prepareBatchableVibrantGroup(
    size_t listIndex,
    const std::shared_ptr<RenderContent> &sourceEntry,
    const DeferredGroup &group,
    const CaptureTarget &capture,
    const std::optional<PixelBounds> &readBounds,
    const std::optional<PixelBounds> &writeBounds,
    double renderScale
) {
    const std::shared_ptr<Layer> layer = group.layer.lock();
    if (!layer || !sourceEntry || group.masksCorners || group.projection || group.masked ||
        group.meshToList || groupDrawsChildren(group) || group.shadow || !group.capturesBackdrop ||
        layer->compositingMode() != CompositingMode::SourceOver) {
        return std::nullopt;
    }
    const size_t node = group.context.instance;
    if (scene_.composition().nodes[node].hasConsumers || scene_.nodes()[node].hasImageShadow) {
        return std::nullopt;
    }
    if (group.chain.nodes.size() != 1 || layer->filters().size() != 1) {
        return std::nullopt;
    }
    const auto &filter = layer->filters().front();
    const auto *vibrant = dynamic_cast<const VibrantColorMatrixFilter *>(filter.get());
    if (!vibrant || group.chain.nodes[0].filter.get() != vibrant || vibrant->preservesSDRInput()) {
        return std::nullopt;
    }
    const double rawWidth = group.context.drawablePixelSize.width;
    const double rawHeight = group.context.drawablePixelSize.height;
    if (!(rawWidth > 0.0) || !(rawHeight > 0.0) || rawWidth > 2048.0 || rawHeight > 2048.0) {
        return std::nullopt;
    }
    const uint32_t slotWidth = static_cast<uint32_t>(std::ceil(rawWidth));
    const uint32_t slotHeight = static_cast<uint32_t>(std::ceil(rawHeight));
    if (slotWidth == 0 || slotHeight == 0) {
        return std::nullopt;
    }
    const auto region = fullCaptureRegion(group, capture, renderScale);
    if (!region) {
        return std::nullopt;
    }
    const size_t captureWidth = capture.surface ? capture.surface->description().allocatedWidth : 0;
    const size_t captureHeight = capture.surface ? capture.surface->description().allocatedHeight : 0;
    if (captureWidth == 0 || captureHeight == 0) {
        return std::nullopt;
    }
    auto captured = std::make_shared<RenderContent>();
    captured->layer = layer;
    captured->surface = capture.surface;
    captured->frame = {
        (*region)[0] / renderScale - capture.offset.x - rectMinX(group.rasterRect),
        (*region)[1] / renderScale - capture.offset.y - rectMinY(group.rasterRect),
        ((*region)[2] - (*region)[0]) / renderScale,
        ((*region)[3] - (*region)[1]) / renderScale,
    };
    captured->opacity = 1.0;
    const Point texel = capture.texelOrigin();
    captured->atlasRect = {
        ((*region)[0] - texel.x) / static_cast<double>(captureWidth),
        ((*region)[1] - texel.y) / static_cast<double>(captureHeight),
        ((*region)[2] - (*region)[0]) / static_cast<double>(captureWidth),
        ((*region)[3] - (*region)[1]) / static_cast<double>(captureHeight),
    };
    captured->sampleRect = captured->atlasRect;
    captured->encoding = colorEncoding();
    captured->state = RenderState::Ready;

    bool failed = false;
    const FilterInputs inputs = inputsForFilter(filter, layer, captured, failed, group.context);
    if (failed) {
        return std::nullopt;
    }
    auto &gate = pointwiseFilterGates_[static_cast<size_t>(PointwiseFilterKind::vibrantColorMatrix)];
    auto draw = vibrantColorMatrixCompositeDraw(*vibrant, inputs, group.context, gate);
    if (!draw) {
        return std::nullopt;
    }
    return PreparedVibrantGroup{
        listIndex,
        sourceEntry,
        layer,
        &group,
        std::move(*draw),
        slotWidth,
        slotHeight,
        readBounds,
        writeBounds,
    };
}

bool FrameBuilder::executeVibrantBatch(
    std::vector<PreparedVibrantGroup> &batch,
    DrawListBackend &backend,
    ContentList &outputs,
    ContentList &consumed
) {
    if (batch.size() < 2) {
        return false;
    }
    const size_t atlasLimit = std::min<size_t>(std::max<size_t>(static_cast<size_t>(maximumTextureDimension_), 256), 2048);
    constexpr size_t kAtlasGutter = 1;
    const auto bucketWidth = [atlasLimit](size_t extent) -> size_t {
        if (extent <= 256) {
            return (std::max<size_t>(extent, 1) + 63) & ~size_t{63};
        }
        if (extent <= 512) {
            return std::min<size_t>(512, atlasLimit);
        }
        if (extent <= 1024) {
            return std::min<size_t>(1024, atlasLimit);
        }
        return atlasLimit;
    };
    const auto bucketHeight = [atlasLimit](size_t extent) -> size_t {
        if (extent <= 128) {
            return (std::max<size_t>(extent, 1) + 63) & ~size_t{63};
        }
        return std::min<size_t>((extent + 127) & ~size_t{127}, atlasLimit);
    };

    std::vector<size_t> packOrder(batch.size());
    for (size_t i = 0; i < batch.size(); ++i) {
        packOrder[i] = i;
    }
    std::stable_sort(packOrder.begin(), packOrder.end(), [&](size_t a, size_t b) {
        if (batch[a].slotHeight != batch[b].slotHeight) {
            return batch[a].slotHeight > batch[b].slotHeight;
        }
        return batch[a].slotWidth > batch[b].slotWidth;
    });

    struct AtlasChunk {
        SurfaceRef atlas;
        std::vector<size_t> itemIndices;
        std::vector<std::array<uint32_t, 2>> itemOffsets;
        size_t width = 0;
        size_t height = 0;
    };
    std::vector<AtlasChunk> chunks;
    AtlasChunk current;
    size_t cursorX = 0;
    size_t cursorY = 0;
    size_t shelfHeight = 0;
    const auto flushChunk = [&]() {
        if (!current.itemIndices.empty()) {
            chunks.push_back(std::move(current));
            current = {};
            cursorX = 0;
            cursorY = 0;
            shelfHeight = 0;
        }
    };
    for (const size_t itemIndex : packOrder) {
        const size_t itemW = batch[itemIndex].slotWidth;
        const size_t itemH = batch[itemIndex].slotHeight;
        if (itemW > atlasLimit || itemH > atlasLimit) {
            return false;
        }
        const bool needsNewRow = cursorX > 0 && cursorX + kAtlasGutter + itemW > atlasLimit;
        size_t placeX = needsNewRow ? 0 : (cursorX > 0 ? cursorX + kAtlasGutter : 0);
        size_t placeY = needsNewRow ? cursorY + shelfHeight + kAtlasGutter : cursorY;
        if (!current.itemIndices.empty() && (placeX + itemW > atlasLimit || placeY + itemH > atlasLimit)) {
            flushChunk();
            placeX = 0;
            placeY = 0;
        }
        current.itemIndices.push_back(itemIndex);
        current.itemOffsets.push_back({static_cast<uint32_t>(placeX), static_cast<uint32_t>(placeY)});
        current.width = std::max(current.width, placeX + itemW);
        current.height = std::max(current.height, placeY + itemH);
        cursorX = placeX + itemW;
        cursorY = placeY;
        shelfHeight = needsNewRow ? itemH : std::max(shelfHeight, itemH);
    }
    flushChunk();

    for (auto &chunk : chunks) {
        const size_t allocW = bucketWidth(chunk.width);
        const size_t allocH = bucketHeight(chunk.height);
        std::vector<BatchedPointwiseDraw> draws;
        draws.reserve(chunk.itemIndices.size());
        for (size_t slot = 0; slot < chunk.itemIndices.size(); ++slot) {
            const PreparedVibrantGroup &item = batch[chunk.itemIndices[slot]];
            const uint32_t placeX = chunk.itemOffsets[slot][0];
            const uint32_t placeY = chunk.itemOffsets[slot][1];
            BatchedPointwiseDraw placed;
            placed.draw = item.draw;
            placed.draw.inputRegion.frameMinPx[0] += static_cast<float>(placeX);
            placed.draw.inputRegion.frameMaxPx[0] += static_cast<float>(placeX);
            placed.draw.inputRegion.frameMinPx[1] += static_cast<float>(placeY);
            placed.draw.inputRegion.frameMaxPx[1] += static_cast<float>(placeY);
            if (placed.draw.secondary) {
                placed.draw.secondaryRegion.frameMinPx[0] += static_cast<float>(placeX);
                placed.draw.secondaryRegion.frameMaxPx[0] += static_cast<float>(placeX);
                placed.draw.secondaryRegion.frameMinPx[1] += static_cast<float>(placeY);
                placed.draw.secondaryRegion.frameMaxPx[1] += static_cast<float>(placeY);
            }
            placed.viewport = {placeX, placeY, item.slotWidth, item.slotHeight};
            draws.push_back(std::move(placed));
        }
        const AttributionScope attribution(recorder_, RenderPassReason::backdrop, batch[chunk.itemIndices.front()].layer.get());
        chunk.atlas = backend.drawVibrantBatch(allocW, allocH, draws);
        if (!chunk.atlas) {
            for (auto &done : chunks) {
                if (done.atlas) {
                    backend.releaseSurface(done.atlas);
                    done.atlas = nullptr;
                }
            }
            return false;
        }
    }

    outputs.assign(batch.size(), nullptr);
    FrameMetrics *metrics = backend.context().frameMetrics.get();
    pointwiseFilterGates_[static_cast<size_t>(PointwiseFilterKind::vibrantColorMatrix)].reset();
    for (auto &chunk : chunks) {
        auto sentinel = std::make_shared<RenderContent>();
        sentinel->surface = chunk.atlas;
        sentinel->pooled = true;
        consumed.push_back(std::move(sentinel));

        const auto &description = chunk.atlas->description();
        const double allocW = static_cast<double>(description.allocatedWidth);
        const double allocH = static_cast<double>(description.allocatedHeight);
        for (size_t slot = 0; slot < chunk.itemIndices.size(); ++slot) {
            const size_t itemIndex = chunk.itemIndices[slot];
            const PreparedVibrantGroup &item = batch[itemIndex];
            const DeferredGroup &group = *item.group;
            const uint32_t placeX = chunk.itemOffsets[slot][0];
            const uint32_t placeY = chunk.itemOffsets[slot][1];

            auto result = std::make_shared<RenderContent>();
            result->layer = item.layer;
            result->surface = chunk.atlas;
            result->pooled = false;
            result->frame = {0, 0, group.context.targetSize.width, group.context.targetSize.height};
            result->atlasRect = {
                static_cast<double>(placeX) / allocW,
                static_cast<double>(placeY) / allocH,
                group.context.drawablePixelSize.width / allocW,
                group.context.drawablePixelSize.height / allocH,
            };
            result->sampleRect = result->atlasRect;
            result->opacity = 1.0;
            result->encoding = colorEncoding();
            result->state = RenderState::Ready;

            std::optional<Rect> entryClip = cropBounds(rectForProjectionBounds(group.clipRect));
            if (const auto vibrantBounds = vibrantCoverageBoundsInList(group)) {
                entryClip = entryClip ? intersection(*entryClip, *vibrantBounds) : vibrantBounds;
            }
            auto entry = entryCompositing(
                result, item.layer, cropBounds(group.rasterRect), entryClip, group.opacity, group.tint, {}, std::nullopt
            );
            if (entry) {
                const auto listMapping = group.context.mapping.offsetBy({group.rasterRect.origin.x, group.rasterRect.origin.y});
                appendRoundedClip(*entry, *item.layer, listMapping);
                if (!item.layer->clipToBounds() && entry->encoding.kind == RenderContentKind::Color) {
                    if (const auto clip = roundedBoundsClip(*item.layer, listMapping)) {
                        appendRoundedClip(*entry, *clip);
                    }
                }
            }
            outputs[itemIndex] = std::move(entry);
            if (metrics) {
                metrics->filterApplications += 1;
            }
        }
    }
    return true;
}

std::optional<FrameBuilder::PreparedMaterialBlurGroup> FrameBuilder::prepareBatchableMaterialBlurGroup(
    size_t listIndex,
    const std::shared_ptr<RenderContent> &sourceEntry,
    const DeferredGroup &group,
    const CaptureTarget &capture,
    double renderScale
) {
    const std::shared_ptr<Layer> layer = group.layer.lock();
    const auto *backdrop = dynamic_cast<const BackdropLayer *>(layer.get());
    if (!layer || !backdrop || !backdrop->hasBackground() || !sourceEntry || group.masksCorners ||
        group.projection || group.masked || group.meshToList || groupDrawsChildren(group) || group.shadow ||
        !group.capturesBackdrop || layer->compositingMode() != CompositingMode::SourceOver) {
        return std::nullopt;
    }
    const size_t node = group.context.instance;
    if (scene_.composition().nodes[node].hasConsumers || scene_.nodes()[node].hasImageShadow) {
        return std::nullopt;
    }
    if (!layer->clipToBounds() && roundedBoundsClip(*layer, group.context.mapping).has_value()) {
        return std::nullopt;
    }
    BackdropBuffer *buffer = backdropBuffer(group);
    if (!buffer || !buffer->output || !(buffer->outputScale < 1.0)) {
        return std::nullopt;
    }
    const auto &state = scene_.backdropState(node);
    if (!state || !state->group || state->group->items.size() <= 1 ||
        state->group->mergedFilters.size() >= layer->filters().size()) {
        return std::nullopt;
    }
    const auto item = std::find_if(state->group->items.begin(), state->group->items.end(), [&](const auto &candidate) {
        return candidate.state == state.get();
    });
    if (item == state->group->items.end()) {
        return std::nullopt;
    }
    const FilterChain chain = layerFilterChain(node);
    if (!filtersMemberOnCaptureGrid(chain) || !canBatchMemberCaptureGrid(chain, *layer)) {
        return std::nullopt;
    }
    if (chain.nodes.size() < 2 || chain.nodes.size() > 3) {
        return std::nullopt;
    }
    const auto *curve = dynamic_cast<const LuminanceCurveMapFilter *>(chain.nodes.front().filter.get());
    const auto *blur = dynamic_cast<const BlurFilter *>(chain.nodes.back().filter.get());
    if (!curve || !blur || chain.nodes.front().colorMatrix.has_value() || chain.nodes.back().colorMatrix.has_value() ||
        blur->intermediateBitDepth() != BlurIntermediateBitDepth::Default) {
        return std::nullopt;
    }
    const FilterChainNode *followingMatrix = nullptr;
    if (chain.nodes.size() == 3) {
        if (chain.nodes[1].filter || !chain.nodes[1].colorMatrix.has_value()) {
            return std::nullopt;
        }
        followingMatrix = &chain.nodes[1];
    }

    const Rect &rasterRect = group.rasterRect;
    const double scale = buffer->outputScale;
    const auto &rect = buffer->outputRect;
    Rect frame = {
        rect.x / scale / renderScale - capture.offset.x - rectMinX(rasterRect),
        rect.y / scale / renderScale - capture.offset.y - rectMinY(rasterRect),
        rect.width / scale / renderScale,
        rect.height / scale / renderScale,
    };
    if (const auto toLayer = inverseClipProjection(item->transform)) {
        const auto toMember = multiply(*toLayer, buffer->updateFromTexel);
        const auto mapped =
            projectedBounds({ProjectionBoundsKind::Finite, {0, 0, static_cast<double>(rect.width), static_cast<double>(rect.height)}}, toMember);
        if (mapped.kind == ProjectionBoundsKind::Finite) {
            const auto listRect = group.layerMapping.apply(mapped.rect);
            frame = {
                listRect.origin.x - rectMinX(rasterRect),
                listRect.origin.y - rectMinY(rasterRect),
                listRect.size.width,
                listRect.size.height,
            };
        }
    }
    auto captured = std::make_shared<RenderContent>();
    captured->layer = layer;
    captured->surface = buffer->output;
    captured->frame = frame;
    captured->opacity = 1.0;
    const auto &outputDesc = buffer->output->description();
    if (outputDesc.allocatedWidth == 0 || outputDesc.allocatedHeight == 0) {
        return std::nullopt;
    }
    captured->atlasRect = {
        0,
        0,
        rect.width / static_cast<double>(outputDesc.allocatedWidth),
        rect.height / static_cast<double>(outputDesc.allocatedHeight),
    };
    captured->sampleRect = captured->atlasRect;
    captured->encoding = colorEncoding();
    captured->state = RenderState::Ready;
    captured->sourceSurfaceSize = buffer->surfaceSize;

    const auto memberRect = group.layerMapping.apply(item->rect);
    const auto clip = offsetRect(memberRect, -rectMinX(rasterRect), -rectMinY(rasterRect));
    if (!cropRenderContent(captured->frame, captured->atlasRect, clip)) {
        return std::nullopt;
    }
    captured->sampleRect = captured->atlasRect;

    const RenderContext &groupLayout = group.context;
    Point chainOrigin = captured->frame.origin;
    const Size size = captured->frame.size;
    RenderContext chainLayout = groupLayout;
    chainLayout.renderScale = renderScale * scale;
    const Size pixels = {std::round(size.width * renderScale * scale), std::round(size.height * renderScale * scale)};
    if (!(pixels.width >= 1.0) || !(pixels.height >= 1.0)) {
        return std::nullopt;
    }
    const double rate = chainLayout.renderScale;
    const int32_t bufW = static_cast<int32_t>(pixels.width);
    const int32_t bufH = static_cast<int32_t>(pixels.height);
    if (bufW <= 0 || bufH <= 0 ||
        static_cast<size_t>(bufW) == pooledTextureDimension(static_cast<size_t>(bufW)) ||
        static_cast<size_t>(bufH) == pooledTextureDimension(static_cast<size_t>(bufH))) {
        return std::nullopt;
    }
    chainLayout.filterOrigin = chainOrigin;
    chainLayout.filterBufferScale = scale;
    chainLayout.drawablePixelSize = {pixels.width, pixels.height};
    chainLayout.targetSize = {size.width, size.height};
    captured->frame = {0, 0, size.width, size.height};

    BackdropFiltering filtering;
    filtering.bufferRect = {0, 0, bufW, bufH};
    filtering.validRect = filtering.bufferRect;
    const auto &mapping = groupLayout.mapping;
    filtering.layerToBuffer = {
        rate * mapping.scaleX, 0, 0, 0, rate * mapping.scaleY, 0,
        rate * (mapping.mapX(0) - chainOrigin.x), rate * (mapping.mapY(0) - chainOrigin.y), 1,
    };
    filtering.reducesFirst = true;

    // Respect raster-cache hits so static cards skip filtering completely.
    if (rasterCacheEnabled_ && scene_.instances(*layer).size() == 1 &&
        state->group->mergedFilters.empty() && !buffer->captureRegion.empty() &&
        !backdrop->disableFilterCache()) {
        const auto &filters = layer->filters();
        if (std::all_of(filters.begin(), filters.end(), [](const auto &filter) {
                return filter->allowsRasterCaching() && filter->sourceLayers().empty();
            })) {
            const Rect uv = captured->atlasRect;
            const auto texels = exteriorOf({
                uv.origin.x * outputDesc.allocatedWidth,
                uv.origin.y * outputDesc.allocatedHeight,
                uv.size.width * outputDesc.allocatedWidth,
                uv.size.height * outputDesc.allocatedHeight,
            }).grownByAPixel();
            const BackdropBuffer::MemberInput inputKey{
                texels, uv, captured->frame, chainOrigin, filtering.layerToBuffer,
                chainLayout.targetMapping, chainLayout.renderScale, chainLayout.tint, chainLayout.opacity
            };
            const auto cachedEntry = buffer->memberRasters.find(layer->renderID());
            if (cachedEntry != buffer->memberRasters.end() && cachedEntry->second.input == inputKey) {
                const RasterCacheKey memberKey{
                    layer->rasterRevision(), {}, chainLayout.renderScale, 0, std::nullopt, cachedEntry->second.version
                };
                if (rasterCache_.find(layer, memberKey)) {
                    return std::nullopt;
                }
            }
        }
    }

    auto curveDraw = luminanceCurveMapDraw(*curve, captured, chainLayout, followingMatrix);
    if (!curveDraw) {
        return std::nullopt;
    }
    auto sequence = backdropGaussianBlurSequence(*blur, layer.get(), chainLayout, filtering, {});
    if (!sequence || sequence->outcome != BlurOutcome::destinationWritten || !sequence->finalScale ||
        *sequence->finalScale == 1.0f || sequence->upsample.has_value() || sequence->passes.empty()) {
        return std::nullopt;
    }

    size_t firstBlurPass = 0;
    int expectedReadLevel = -1;
    if (sequence->passes.front().kind == BlurPassKind::copy &&
        sequence->passes.front().readLevel == -1 &&
        sequence->passes.front().target == BlurPassTarget::level &&
        sequence->passes.front().levelSurfaceBounds == filtering.bufferRect) {
        firstBlurPass = 1;
        expectedReadLevel = sequence->passes.front().writeLevel;
    }
    if (firstBlurPass >= sequence->passes.size()) {
        return std::nullopt;
    }
    for (size_t idx = firstBlurPass; idx < sequence->passes.size(); ++idx) {
        const BlurPass &pass = sequence->passes[idx];
        const bool last = idx + 1 == sequence->passes.size();
        if (pass.edges == BlurEdgeTreatment::replicate ||
            pass.reinterpretsDestination ||
            blurRenderFragment(pass) == BlurRenderFragment::unsupported ||
            pass.readLevel != expectedReadLevel) {
            return std::nullopt;
        }
        if (last) {
            if (pass.target != BlurPassTarget::destination ||
                pass.destinationBounds.width <= 0 || pass.destinationBounds.height <= 0) {
                return std::nullopt;
            }
        } else {
            if (pass.target != BlurPassTarget::level ||
                pass.levelSurfaceBounds.width <= 0 || pass.levelSurfaceBounds.height <= 0) {
                return std::nullopt;
            }
            expectedReadLevel = pass.writeLevel;
        }
    }
    if (sequence->passes[firstBlurPass].readSurfaceBounds != filtering.bufferRect) {
        return std::nullopt;
    }

    PreparedMaterialBlurGroup prepared;
    prepared.listIndex = listIndex;
    prepared.sourceEntry = sourceEntry;
    prepared.layer = layer;
    prepared.group = &group;
    prepared.item.curveDraw = std::move(*curveDraw);
    prepared.item.curveWidth = static_cast<uint32_t>(filtering.bufferRect.width);
    prepared.item.curveHeight = static_cast<uint32_t>(filtering.bufferRect.height);
    prepared.item.outputBounds = sequence->passes.back().destinationBounds;
    prepared.item.blurSequence = std::move(*sequence);
    prepared.item.firstBlurPass = firstBlurPass;
    prepared.chainOrigin = chainOrigin;
    prepared.chainRenderScale = chainLayout.renderScale;
    prepared.bufferRect = filtering.bufferRect;
    prepared.finalScale = *prepared.item.blurSequence.finalScale;
    prepared.sourceSurfaceSize = captured->sourceSurfaceSize;
    prepared.filterApplicationCount = chain.nodes.size();
    return prepared;
}

bool FrameBuilder::executeMaterialBlurBatch(
    std::vector<PreparedMaterialBlurGroup> &batch,
    DrawListBackend &backend,
    ContentList &outputs,
    ContentList &consumed
) {
    if (batch.size() < 2) {
        return false;
    }
    const auto stageCountOf = [](const PreparedMaterialBlurGroup &item) -> size_t {
        return item.item.blurSequence.passes.size() - item.item.firstBlurPass;
    };
    const auto hasMatrixOf = [](const PreparedMaterialBlurGroup &item) -> bool {
        const auto *curve = std::get_if<LuminanceCurveMapDraw>(&item.item.curveDraw.values);
        return curve && curve->colorMatrix.has_value();
    };
    const size_t expectedStages = stageCountOf(batch.front());
    const bool expectedMatrix = hasMatrixOf(batch.front());
    std::vector<BatchedMaterialBlurItem> items;
    items.reserve(batch.size());
    for (const auto &entry : batch) {
        if (stageCountOf(entry) != expectedStages || hasMatrixOf(entry) != expectedMatrix) {
            return false;
        }
        items.push_back(entry.item);
    }
    const AttributionScope attribution(recorder_, RenderPassReason::backdrop, batch.front().layer.get());
    auto batchedResult = backend.drawMaterialBlurBatch(items);
    if (!batchedResult || !batchedResult->atlas || batchedResult->slots.size() != batch.size()) {
        return false;
    }

    auto sentinel = std::make_shared<RenderContent>();
    sentinel->surface = batchedResult->atlas;
    sentinel->pooled = true;
    consumed.push_back(std::move(sentinel));

    const auto &description = batchedResult->atlas->description();
    const double allocW = static_cast<double>(description.allocatedWidth);
    const double allocH = static_cast<double>(description.allocatedHeight);
    outputs.assign(batch.size(), nullptr);
    FrameMetrics *metrics = backend.context().frameMetrics.get();
    for (size_t i = 0; i < batch.size(); ++i) {
        const PreparedMaterialBlurGroup &item = batch[i];
        const DeferredGroup &group = *item.group;
        const auto &slot = batchedResult->slots[i];
        const PixelBounds &outRect = item.item.outputBounds;
        const double outScale = item.chainRenderScale * static_cast<double>(item.finalScale);

        auto result = std::make_shared<RenderContent>();
        result->layer = item.layer;
        result->surface = batchedResult->atlas;
        result->pooled = false;
        result->sourceSurfaceSize = item.sourceSurfaceSize;
        result->frame = {
            (outRect.x / static_cast<double>(item.finalScale) - item.bufferRect.x) / item.chainRenderScale +
                item.chainOrigin.x,
            (outRect.y / static_cast<double>(item.finalScale) - item.bufferRect.y) / item.chainRenderScale +
                item.chainOrigin.y,
            outRect.width / outScale,
            outRect.height / outScale,
        };
        result->atlasRect = {
            static_cast<double>(slot[0]) / allocW,
            static_cast<double>(slot[1]) / allocH,
            static_cast<double>(outRect.width) / allocW,
            static_cast<double>(outRect.height) / allocH,
        };
        result->sampleRect = result->atlasRect;
        result->opacity = 1.0;
        result->encoding = colorEncoding();
        result->state = RenderState::Ready;

        const std::optional<Rect> entryClip = cropBounds(rectForProjectionBounds(group.clipRect));
        auto entry = entryCompositing(
            result, item.layer, cropBounds(group.rasterRect), entryClip, group.opacity, group.tint, {}, std::nullopt
        );
        if (entry) {
            const auto listMapping = group.context.mapping.offsetBy({group.rasterRect.origin.x, group.rasterRect.origin.y});
            appendRoundedClip(*entry, *item.layer, listMapping);
        }
        outputs[i] = std::move(entry);
        if (metrics) {
            metrics->filterApplications += item.filterApplicationCount;
        }
    }
    return true;
}

} // namespace ipr::rendering
