//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Diagnostics/Diagnostics.h"
#include "Rendering/BackdropUpdate.h"
#include "Rendering/CompositeBatcher.h"
#include "Rendering/DamageRegion.h"
#include "Rendering/FrameBuilder.h"
#include "Rendering/Occlusion.h"
#include "Scene/PortalLayer.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace ipr::rendering {

namespace {

/// Whether two surfaces are the same native texture (both absent counts as the same).
bool sameSurface(const SurfaceRef &a, const SurfaceRef &b) {
    const void *left = a ? a->backendObject() : nullptr;
    const void *right = b ? b->backendObject() : nullptr;
    return left == right;
}

/// The surface's allocated extent, zero for none.
size_t allocatedWidth(const SurfaceRef &surface) {
    return surface ? surface->description().allocatedWidth : 0;
}

size_t allocatedHeight(const SurfaceRef &surface) {
    return surface ? surface->description().allocatedHeight : 0;
}

bool hasNestedGroup(const DeferredGroup &group) {
    return std::any_of(group.children.begin(), group.children.end(), [](const auto &child) {
        return child->deferredGroup != nullptr;
    });
}

std::optional<PixelBounds> targetPixelBoundsForRect(
    const Rect &rect,
    Point translation,
    Point surfaceOrigin,
    double renderScale,
    int32_t pad
) {
    if (isNullRect(rect) || !(rect.size.width > 0.0) || !(rect.size.height > 0.0) ||
        !std::isfinite(rect.origin.x) || !std::isfinite(rect.origin.y) ||
        !std::isfinite(rect.size.width) || !std::isfinite(rect.size.height)) {
        return std::nullopt;
    }
    const Rect standard = standardized(rect);
    const double minX = std::floor((rectMinX(standard) + translation.x) * renderScale - surfaceOrigin.x) - pad;
    const double minY = std::floor((rectMinY(standard) + translation.y) * renderScale - surfaceOrigin.y) - pad;
    const double maxX = std::ceil((rectMaxX(standard) + translation.x) * renderScale - surfaceOrigin.x) + pad;
    const double maxY = std::ceil((rectMaxY(standard) + translation.y) * renderScale - surfaceOrigin.y) + pad;
    if (!std::isfinite(minX) || !std::isfinite(minY) || !std::isfinite(maxX) || !std::isfinite(maxY) ||
        maxX <= minX || maxY <= minY) {
        return std::nullopt;
    }
    constexpr double kMaxCoord = double(1 << 29);
    const int32_t x0 = static_cast<int32_t>(std::clamp(minX, -kMaxCoord, kMaxCoord));
    const int32_t y0 = static_cast<int32_t>(std::clamp(minY, -kMaxCoord, kMaxCoord));
    const int32_t x1 = static_cast<int32_t>(std::clamp(maxX, -kMaxCoord, kMaxCoord));
    const int32_t y1 = static_cast<int32_t>(std::clamp(maxY, -kMaxCoord, kMaxCoord));
    return PixelBounds{x0, y0, x1 - x0, y1 - y0};
}

bool intersectsBounds(PixelBounds a, PixelBounds b) {
    return !isEmptyPixelBounds(intersectedPixelBounds(a, b));
}

bool intersectsAny(PixelBounds bounds, const std::vector<PixelBounds> &list) {
    for (const auto &candidate : list) {
        if (intersectsBounds(bounds, candidate)) {
            return true;
        }
    }
    return false;
}

void appendTransparentRest(
    const RenderContent &entry,
    const std::optional<Rect> &clip,
    const Rect &frame,
    const Rect &target,
    CompositeBatcher &batcher
) {
    if (!needsTransparentSource(entry.compositingMode)) {
        return;
    }
    const auto region = clip ? intersection(*clip, target) : std::optional<Rect>(standardized(target));
    if (!region || !(region->size.width > 0) || !(region->size.height > 0)) {
        return;
    }
    const double minX = rectMinX(*region);
    const double minY = rectMinY(*region);
    const double maxX = rectMaxX(*region);
    const double maxY = rectMaxY(*region);
    std::vector<Rect> bands;
    const auto drawn = intersection(frame, *region);
    if (!drawn || !(drawn->size.width > 0) || !(drawn->size.height > 0)) {
        bands.push_back(*region);
    } else {
        const double drawnMinX = rectMinX(*drawn);
        const double drawnMinY = rectMinY(*drawn);
        const double drawnMaxX = rectMaxX(*drawn);
        const double drawnMaxY = rectMaxY(*drawn);
        bands.push_back({minX, minY, maxX - minX, drawnMinY - minY});
        bands.push_back({minX, drawnMaxY, maxX - minX, maxY - drawnMaxY});
        bands.push_back({minX, drawnMinY, drawnMinX - minX, drawnMaxY - drawnMinY});
        bands.push_back({drawnMaxX, drawnMinY, maxX - drawnMaxX, drawnMaxY - drawnMinY});
    }
    for (const auto &band : bands) {
        if (!(band.size.width > 0) || !(band.size.height > 0)) {
            continue;
        }
        auto rest = std::make_shared<RenderContent>();
        rest->layer = entry.layer;
        rest->frame = band;
        rest->atlasRect = rest->sampleRect = {0, 0, 1, 1};
        rest->opacity = 1;
        rest->solidColor = std::array<double, 4>{0, 0, 0, 0};
        rest->compositingMode = entry.compositingMode;
        rest->encoding = colorEncoding();
        rest->state = RenderState::Ready;
        batcher.append(rest);
    }
}

/// A group's image shadow (`DeferredGroup::shadow`) with the clips the list applies to the group's own entry:
/// called before that entry is composited (`after` false) and after it, it composites the shadow at the one its
/// order names (`appendImageShadowEntries`).
void appendGroupShadow(
    const DeferredGroup &group,
    const RenderContent &entry,
    bool after,
    CompositeBatcher &batcher,
    ContentList &consumed
) {
    if (!group.shadow || group.shadowAfter != after) {
        return;
    }
    copyRoundedClips(entry, *group.shadow);
    batcher.append(group.shadow);
    if (group.shadow->pooled || group.shadow->maskDraw) {
        consumed.push_back(group.shadow);
    }
}

} // namespace

std::vector<bool> occludedDrawListEntries(const ContentList &contents, Point translation, double renderScale) {
    std::vector<OcclusionEntry> entries;
    entries.reserve(contents.size());
    bool hasCover = false;
    for (const auto &content : contents) {
        OcclusionEntry entry;
        entry.frame = {(content->frame.origin.x + translation.x) * renderScale, (content->frame.origin.y + translation.y) * renderScale,
            content->frame.size.width * renderScale, content->frame.size.height * renderScale};
        entry.barrier = content->deferredGroup != nullptr || content->referencedOutput != nullptr ||
            content->state == RenderState::Failed;
        const bool draws = content->compositesInParent && content->state == RenderState::Ready &&
            content->encoding.kind == RenderContentKind::Color;
        entry.covers = !entry.barrier && draws && content->solidColor && (*content->solidColor)[3] == 1.0 &&
                       content->opacity == 1.0 &&
                       content->compositingMode == CompositingMode::SourceOver &&
                       content->roundedClips.empty() && !hasEdgeCoverage(content->edgeCoverage) && !content->maskDraw;
        hasCover |= entry.covers;
        entries.push_back(entry);
    }
    if (!hasCover) {
        return {};
    }
    return occludedEntries(entries);
}

bool FrameBuilder::releasesConsumedSurface(const RenderContent &content) const {
    // Deferred effects may be copied and drawn more than once. Keep the sampled field leased until
    // the pool ends the frame, rather than returning it after the first draw.
    if (content.sdfEffect || !content.pooled || !content.surface) {
        return false;
    }
    for (const auto &[node, source] : sourceResults_) {
        if (source && sameSurface(source->surface, content.surface)) {
            return false;
        }
    }
    return true;
}

void FrameBuilder::drawList(const DrawListRequest &request, DrawListBackend &backend) {
    if (!request.contents || !request.target || !backend.canDrawComposites()) {
        return;
    }
    const ContentList &contents = *request.contents;
    const SurfaceRef &target = request.target;
    const CaptureTarget *capture = request.capture;
    const Point translation = request.translation;
    const bool capturesPreviousContents = request.capturesPreviousContents;
    const RenderContext &context = backend.context();
    FrameMetrics *metrics = context.frameMetrics.get();
    const size_t targetWidth = allocatedWidth(target);
    const size_t targetHeight = allocatedHeight(target);

    // A backdrop group's capture surface keeps the destination's pixel space: clip space is computed
    // against the destination's extent and the surface's passes are placed at minus its origin.
    const bool capturesTarget = capture && sameSurface(capture->surface, target);
    const bool drawsGroupSurface = capturesTarget && capture->groupSurface;
    const Point surfaceOrigin = drawsGroupSurface ? capture->texelOrigin() : Point{0, 0};
    const Size targetPixelSize = drawsGroupSurface ? Size{capture->pixelSize.width, capture->pixelSize.height}
                                                   : Size{(double)targetWidth, (double)targetHeight};
    const double renderScale = context.renderScale;
    // The target's texels in the list's points: a fragment's pixel is (point + translation) × scale less
    // the surface's origin.
    const Rect targetRect{surfaceOrigin.x / renderScale - translation.x, surfaceOrigin.y / renderScale - translation.y,
        targetWidth / renderScale, targetHeight / renderScale};
    // Every list is drawn at a whole-pixel translation: a corner mask rounds its regions to the
    // list's pixels, which match the coverage the shader evaluates at pixel centres only then.
    IPR_ASSERT(
        std::fabs(translation.x * renderScale - std::round(translation.x * renderScale)) < 1e-3 &&
            std::fabs(translation.y * renderScale - std::round(translation.y * renderScale)) < 1e-3,
        "a draw list is drawn at a whole-pixel translation"
    );

    // Flush pending writes before a capture that reads them. Independent captures can execute
    // before the pending composites; the batcher preserves painter's order for their outputs.
    LoadAction loadAction = request.loadsTarget ? LoadAction::load : LoadAction::clear;
    CompositeBatcher batcher(renderScale, compositeVariantsEnabled_);
    std::vector<PixelBounds> pendingTargetWrites;
    bool pendingUnboundedWrite = false;
    const auto recordTargetWrite = [&](const Rect &frame, CompositingMode mode) {
        if (needsTransparentSource(mode)) {
            pendingUnboundedWrite = true;
            return;
        }
        const auto bounds = targetPixelBoundsForRect(frame, translation, surfaceOrigin, renderScale, 1);
        if (bounds) {
            pendingTargetWrites.push_back(*bounds);
        } else {
            pendingUnboundedWrite = true;
        }
    };
    const auto appendToBatcher = [&](const std::shared_ptr<RenderContent> &entry) {
        batcher.append(entry);
        recordTargetWrite(entry->frame, entry->compositingMode);
    };
    const auto drawRun = [&]() {
        if (batcher.batches().empty() && loadAction == LoadAction::load) {
            return; // Nothing to draw, nothing to clear.
        }
        CompositeRun run;
        run.translation = translation;
        run.renderScale = renderScale;
        run.targetPixelSize = targetPixelSize;
        run.surfaceOriginX = surfaceOrigin.x;
        run.surfaceOriginY = surfaceOrigin.y;
        run.scissorWidth = static_cast<uint32_t>(targetWidth);
        run.scissorHeight = static_cast<uint32_t>(targetHeight);
        backend.drawCompositeRun(batcher, run, loadAction);
        loadAction = LoadAction::load;
        pendingTargetWrites.clear();
        pendingUnboundedWrite = false;
    };

    // Source surfaces and the margins that depend on them are settled before any read is ordered.
    if (capture) {
        prepareSourceSurfaces(contents, *capture, backend.context().renderScale);
    }
    // Pooled surfaces this pass consumes; returned once the pass is recorded.
    ContentList consumed;
    const auto appendGroupOutput = [&](const DeferredGroup &group, const RenderContent &sourceEntry,
                                       const std::shared_ptr<RenderContent> &output) {
        if (!output || output->state != RenderState::Ready || output->encoding.kind != RenderContentKind::Color) {
            return;
        }
        copyRoundedClips(sourceEntry, *output);
        if (!sourceEntry.compositesInParent) {
            return;
        }
        appendGroupShadow(group, sourceEntry, false, batcher, consumed);
        if (group.shadow && !group.shadowAfter) {
            recordTargetWrite(group.shadow->frame, group.shadow->compositingMode);
        }
        appendToBatcher(output);
        appendTransparentRest(sourceEntry, sourceEntry.transparentSourceClip, output->frame, targetRect, batcher);
        if (needsTransparentSource(sourceEntry.compositingMode)) {
            pendingUnboundedWrite = true;
        }
        if (output->pooled || output->maskDraw) {
            consumed.push_back(output);
        }
        appendGroupShadow(group, sourceEntry, true, batcher, consumed);
        if (group.shadow && group.shadowAfter) {
            recordTargetWrite(group.shadow->frame, group.shadow->compositingMode);
        }
    };
    // A local raster whose captures read an accumulated copy of the target beneath it (a projected
    // container's replay), as the group trace reports it.
    const bool accumulates = capturesPreviousContents && capture && !capturesTarget;
    // Entries whose every pixel a later opaque fill replaces.
    std::vector<bool> occluded;
    if (contents.size() > 1 && occlusionCullingEnabled()) {
        occluded = occludedDrawListEntries(contents, translation, renderScale);
    }
    const bool atOrigin = capture && capture->offset.x == 0 && capture->offset.y == 0 && translation.x == 0 &&
        translation.y == 0;
    std::unordered_map<const DeferredGroup *, std::shared_ptr<RenderContent>> retainedEarly;
    if (!backend.hasOpenPass() && capturesTarget && !capturesPreviousContents && atOrigin) {
        constexpr uint64_t kEarlyRetentionBytes = uint64_t(1) << 25;
        uint64_t retainedBytes = 0;
        const bool batchesMaterials = backend.supportsMaterialBlurBatching();
        std::vector<PreparedMaterialBlurGroup> earlyMaterials;
        for (size_t i = 0; i < contents.size(); ++i) {
            const auto &content = contents[i];
            const auto &group = content->deferredGroup;
            if (!group || group->masksCorners || group->projection || !group->capturesBackdrop ||
                !content->compositesInParent || content->referencedOutput || filtersBackdropInPlace(*group) ||
                drawsUpInPass(*group) || hasNestedGroup(*group) || !backdropGroupKeepsBuffer(*group)) {
                continue;
            }
            if (retainedBytes >= kEarlyRetentionBytes) {
                break;
            }
            if (batchesMaterials && earlyMaterials.size() < 32) {
                if (auto prepared = prepareBatchableMaterialBlurGroup(i, content, *group, *capture, renderScale)) {
                    earlyMaterials.push_back(std::move(*prepared));
                    continue;
                }
            }
            auto output = drawDeferredGroup(group, capture, target, false, backend);
            if (output && output->surface) {
                retainedBytes += backend.allocatedBytes(output->surface);
            }
            retainedEarly[group.get()] = output;
            if (metrics) {
                metrics->earlyRetainedGroups += 1;
            }
        }
        if (!earlyMaterials.empty()) {
            const auto bucketKey = [](const PreparedMaterialBlurGroup &entry) -> uint64_t {
                const size_t stages = entry.item.blurSequence.passes.size() - entry.item.firstBlurPass;
                const auto *curve = std::get_if<LuminanceCurveMapDraw>(&entry.item.curveDraw.values);
                const bool hasMatrix = curve && curve->colorMatrix.has_value();
                return (static_cast<uint64_t>(stages) << 1) | (hasMatrix ? 1ull : 0ull);
            };
            std::vector<bool> handled(earlyMaterials.size(), false);
            for (size_t start = 0; start < earlyMaterials.size(); ++start) {
                if (handled[start]) {
                    continue;
                }
                const uint64_t key = bucketKey(earlyMaterials[start]);
                std::vector<PreparedMaterialBlurGroup> bucket;
                for (size_t next = start; next < earlyMaterials.size(); ++next) {
                    if (!handled[next] && bucketKey(earlyMaterials[next]) == key) {
                        handled[next] = true;
                        bucket.push_back(std::move(earlyMaterials[next]));
                    }
                }
                ContentList batchOutputs;
                if (bucket.size() >= 2 && executeMaterialBlurBatch(bucket, backend, batchOutputs, consumed)) {
                    for (size_t item = 0; item < bucket.size(); ++item) {
                        retainedEarly[bucket[item].group] = batchOutputs[item];
                        if (metrics) {
                            metrics->earlyRetainedGroups += 1;
                        }
                    }
                } else {
                    for (const auto &item : bucket) {
                        auto output = drawDeferredGroup(
                            item.sourceEntry->deferredGroup, capture, target, false, backend
                        );
                        retainedEarly[item.group] = output;
                        if (metrics) {
                            metrics->earlyRetainedGroups += 1;
                        }
                    }
                }
            }
        }
    }

    struct GroupTargetRelation {
        CaptureTarget localCapture;
        const CaptureTarget *listCapture = nullptr;
        bool listCapturesTarget = false;
        bool samplesDestination = false;
        bool directComposition = false;
        bool inPass = false;
        bool accumulatesCapture = false;
        bool unboundedBarrier = false;
        bool readsTarget = false;
        std::optional<PixelBounds> readBounds;
        std::optional<PixelBounds> writeBounds;
        std::vector<size_t> nestedProducers;
        std::vector<const BackdropGroup *> nestedBackdropGroups;
    };
    const auto regionToTargetPixels = [&](const std::array<float, 4> &region,
                                          const CaptureTarget &regionCapture,
                                          bool mapsFromParentCapture) -> std::optional<PixelBounds> {
        double originX = 0.0;
        double originY = 0.0;
        if (mapsFromParentCapture) {
            originX = (regionCapture.offset.x - translation.x) * renderScale;
            originY = (regionCapture.offset.y - translation.y) * renderScale;
        } else {
            const Point texel = regionCapture.texelOrigin();
            originX = texel.x;
            originY = texel.y;
        }
        const int32_t x0 = static_cast<int32_t>(std::floor(region[0] - originX)) - 1;
        const int32_t y0 = static_cast<int32_t>(std::floor(region[1] - originY)) - 1;
        const int32_t x1 = static_cast<int32_t>(std::ceil(region[2] - originX)) + 1;
        const int32_t y1 = static_cast<int32_t>(std::ceil(region[3] - originY)) + 1;
        if (x1 <= x0 || y1 <= y0) {
            return std::nullopt;
        }
        PixelBounds bounds{x0, y0, x1 - x0, y1 - y0};
        if (mapsFromParentCapture) {
            const PixelBounds clamped = intersectedPixelBounds(
                bounds, PixelBounds{0, 0, static_cast<int32_t>(targetWidth), static_cast<int32_t>(targetHeight)}
            );
            return isEmptyPixelBounds(clamped) ? std::nullopt : std::optional<PixelBounds>(clamped);
        }
        return bounds;
    };
    const auto inspectDeferredGroup = [&](const RenderContent &entry, const DeferredGroup &group,
                                          const std::shared_ptr<Layer> &groupLayer) {
        GroupTargetRelation info;
        info.listCapture = capture;
        if (capture && !capturesTarget && readsLocalDestination(group)) {
            info.localCapture = {target, Size{(double)targetWidth, (double)targetHeight}, translation};
            info.listCapture = &info.localCapture;
        }
        info.listCapturesTarget = info.listCapture && sameSurface(info.listCapture->surface, target);
        const bool listAtOrigin = info.listCapture && info.listCapture->offset.x == 0 &&
            info.listCapture->offset.y == 0 && translation.x == 0 && translation.y == 0;
        const bool nested = hasNestedGroup(group);
        const bool directCapture =
            group.capturesBackdrop && info.listCapturesTarget && listAtOrigin && !nested;
        info.samplesDestination = directCapture && entry.compositesInParent &&
            ((drawsGroupSurface && info.listCapture == capture) ||
                (info.listCapture->pixelSize.width == (double)targetWidth &&
                    info.listCapture->pixelSize.height == (double)targetHeight)) &&
            !groupDrawsChildren(group) && !group.meshToList && !group.masked && filtersBackdropInPlace(group);
        info.directComposition = info.samplesDestination && backend.supportsProgrammableBlending();
        info.inPass = group.capturesBackdrop && !info.samplesDestination && drawsUpInPass(group);
        info.accumulatesCapture = (capturesPreviousContents || readsBackdropThroughSurfaces(group)) &&
            info.listCapture && !info.listCapturesTarget;
        info.unboundedBarrier = group.masksCorners || group.meshToList.has_value() || group.shadow != nullptr ||
            needsTransparentSource(entry.compositingMode) || entry.transparentSourceClip.has_value() ||
            (info.accumulatesCapture && !capture);
        if (!info.unboundedBarrier && dynamic_cast<const PortalLayer *>(groupLayer.get())) {
            info.unboundedBarrier = true;
        }
        if (!info.unboundedBarrier && (nested || group.projection.has_value())) {
            const std::function<bool(const DeferredGroup &, int)> collectNested =
                [&](const DeferredGroup &parentGroup, int depth) -> bool {
                if (depth > 4) {
                    return false;
                }
                for (const auto &child : parentGroup.children) {
                    if (!child || child->referencedOutput || needsTransparentSource(child->compositingMode) ||
                        child->transparentSourceClip.has_value()) {
                        return false;
                    }
                    if (const auto &cg = child->deferredGroup) {
                        const std::shared_ptr<Layer> cgLayer = cg->layer.lock();
                        if (cg->masksCorners || cg->meshToList.has_value() || cg->shadow != nullptr ||
                            dynamic_cast<const PortalLayer *>(cgLayer.get())) {
                            return false;
                        }
                        info.nestedProducers.push_back(cg->context.instance);
                        if (cg->capturesBackdrop) {
                            const auto &state = scene_.backdropState(cg->context.instance);
                            if (state && state->group) {
                                info.nestedBackdropGroups.push_back(state->group.get());
                            }
                            if (info.listCapturesTarget && !cg->projection && !parentGroup.projection &&
                                backdropGroupNeedsCapture(*cg)) {
                                const auto groupRead =
                                    backdropCaptureReadBounds(*cg, *info.listCapture, renderScale);
                                if (!groupRead) {
                                    return false;
                                }
                                info.readBounds = info.readBounds
                                    ? unitedPixelBounds(*info.readBounds, *groupRead)
                                    : *groupRead;
                            }
                        }
                        if (!collectNested(*cg, depth + 1)) {
                            return false;
                        }
                    }
                }
                return true;
            };
            if (!collectNested(group, 0)) {
                info.unboundedBarrier = true;
            }
        }
        const std::optional<Rect> vibrantBounds = vibrantCoverageBoundsInList(group);
        if (entry.compositesInParent) {
            if (vibrantBounds) {
                info.writeBounds = targetPixelBoundsForRect(*vibrantBounds, translation, surfaceOrigin, renderScale, 0);
            } else {
                const Rect writeRect = (!isNullRect(group.rasterRect) && group.rasterRect.size.width > 0.0 &&
                    group.rasterRect.size.height > 0.0)
                    ? united(standardized(entry.frame), standardized(group.rasterRect))
                    : entry.frame;
                info.writeBounds = targetPixelBoundsForRect(writeRect, translation, surfaceOrigin, renderScale, 1);
            }
            if (!info.writeBounds) {
                info.unboundedBarrier = true;
            }
        }
        if (!info.listCapturesTarget && !info.accumulatesCapture && !group.masksCorners) {
            info.readsTarget = false;
            info.readBounds = std::nullopt;
        } else if (info.unboundedBarrier) {
            info.readsTarget = true;
            info.readBounds = std::nullopt;
        } else if (info.accumulatesCapture) {
            if (const auto region = accumulatorRegion(group, *capture, renderScale)) {
                info.readBounds = regionToTargetPixels(*region, *capture, true);
                info.readsTarget = info.readBounds.has_value();
            } else {
                info.readsTarget = false;
                info.readBounds = std::nullopt;
            }
        } else if (group.projection.has_value() || nested) {
            if (const auto region = accumulatorRegion(group, *info.listCapture, renderScale)) {
                if (const auto mapped = regionToTargetPixels(*region, *info.listCapture, false)) {
                    info.readBounds = info.readBounds
                        ? unitedPixelBounds(*info.readBounds, *mapped)
                        : *mapped;
                }
            }
            if (group.capturesBackdrop && !group.projection && backdropGroupNeedsCapture(group)) {
                if (const auto groupRead = backdropCaptureReadBounds(group, *info.listCapture, renderScale)) {
                    info.readBounds = info.readBounds
                        ? unitedPixelBounds(*info.readBounds, *groupRead)
                        : *groupRead;
                } else {
                    info.unboundedBarrier = true;
                    info.readsTarget = true;
                    info.readBounds = std::nullopt;
                }
            }
            if (!info.unboundedBarrier) {
                info.readsTarget = info.readBounds.has_value();
            }
        } else if (!group.capturesBackdrop) {
            info.readsTarget = false;
        } else if (info.samplesDestination) {
            if (const auto region = fullCaptureRegion(group, *info.listCapture, renderScale)) {
                const Point texel = info.listCapture->texelOrigin();
                const int32_t x0 = static_cast<int32_t>(std::floor((*region)[0] - texel.x)) - 1;
                const int32_t y0 = static_cast<int32_t>(std::floor((*region)[1] - texel.y)) - 1;
                const int32_t x1 = static_cast<int32_t>(std::ceil((*region)[2] - texel.x)) + 1;
                const int32_t y1 = static_cast<int32_t>(std::ceil((*region)[3] - texel.y)) + 1;
                if (x1 > x0 && y1 > y0) {
                    info.readBounds = PixelBounds{x0, y0, x1 - x0, y1 - y0};
                    if (vibrantBounds) {
                        if (const auto clippedRead =
                                targetPixelBoundsForRect(*vibrantBounds, translation, surfaceOrigin, renderScale, 1)) {
                            const PixelBounds narrowed = intersectedPixelBounds(*info.readBounds, *clippedRead);
                            if (isEmptyPixelBounds(narrowed)) {
                                info.readBounds = std::nullopt;
                            } else {
                                info.readBounds = narrowed;
                            }
                        }
                    }
                }
            }
            info.readsTarget = info.readBounds.has_value();
        } else if (backdropGroupNeedsCapture(group)) {
            info.readBounds = backdropCaptureReadBounds(group, *info.listCapture, renderScale);
            if (info.readBounds && vibrantBounds) {
                const auto &state = scene_.backdropState(group.context.instance);
                if (state && state->group && state->group->items.size() == 1 && state->group->mergedFilterCount == 0 &&
                    !state->group->tracksLuma) {
                    if (const auto clippedRead =
                            targetPixelBoundsForRect(*vibrantBounds, translation, surfaceOrigin, renderScale, 0)) {
                        const PixelBounds narrowed = intersectedPixelBounds(*info.readBounds, *clippedRead);
                        if (isEmptyPixelBounds(narrowed)) {
                            info.readBounds = std::nullopt;
                        } else {
                            info.readBounds = narrowed;
                        }
                    }
                }
            }
            info.readsTarget = info.readBounds.has_value();
        }
        return info;
    };

    const auto nodeDependsOnSkippedProducer = [&](size_t consumerNode,
                                                  const std::unordered_set<size_t> &skippedProducers) {
        for (const auto &binding : scene_.filterSources()) {
            if (binding.consumerNode != consumerNode) {
                continue;
            }
            const size_t sourceNode = scene_.resolveSource(binding.source, consumerNode);
            if (sourceNode != noNode && skippedProducers.contains(sourceNode)) {
                return true;
            }
        }
        for (const auto &use : scene_.outputUses()) {
            if (use.consumer == consumerNode && skippedProducers.contains(use.source)) {
                return true;
            }
        }
        return false;
    };
    const auto groupDependsOnSkippedProducer = [&](const DeferredGroup &group,
                                                   const GroupTargetRelation &info,
                                                   const std::unordered_set<size_t> &skippedProducers) {
        if (skippedProducers.empty()) {
            return false;
        }
        if (nodeDependsOnSkippedProducer(group.context.instance, skippedProducers)) {
            return true;
        }
        for (const size_t nestedNode : info.nestedProducers) {
            if (nodeDependsOnSkippedProducer(nestedNode, skippedProducers)) {
                return true;
            }
        }
        return false;
    };
    const auto groupUsesSkippedBackdrop = [&](const DeferredGroup &group,
                                              const GroupTargetRelation &info,
                                              const std::unordered_set<const BackdropGroup *> &skippedBackdropGroups) {
        if (skippedBackdropGroups.empty()) {
            return false;
        }
        if (group.capturesBackdrop) {
            const auto &state = scene_.backdropState(group.context.instance);
            if (state && state->group && skippedBackdropGroups.contains(state->group.get())) {
                return true;
            }
        }
        for (const BackdropGroup *nestedGroup : info.nestedBackdropGroups) {
            if (skippedBackdropGroups.contains(nestedGroup)) {
                return true;
            }
        }
        return false;
    };
    const auto recordGroupDependencies = [&](const DeferredGroup &group,
                                             const GroupTargetRelation &info,
                                             std::unordered_set<size_t> &skippedProducers,
                                             std::unordered_set<const BackdropGroup *> &skippedBackdropGroups) {
        skippedProducers.insert(group.context.instance);
        skippedProducers.insert(info.nestedProducers.begin(), info.nestedProducers.end());
        if (group.capturesBackdrop) {
            const auto &state = scene_.backdropState(group.context.instance);
            if (state && state->group) {
                skippedBackdropGroups.insert(state->group.get());
            }
        }
        skippedBackdropGroups.insert(info.nestedBackdropGroups.begin(), info.nestedBackdropGroups.end());
    };

    struct CornerMaskGroupSummary {
        PixelBounds cornerBounds{};
        PixelBounds readBounds{};
        PixelBounds writeBounds{};
        std::vector<size_t> childProducers;
        std::vector<const BackdropGroup *> childBackdropGroups;
    };
    const auto inspectCornerMaskGroup =
        [&](const DeferredGroup &maskGroup, const PixelBounds &cornerBounds) -> std::optional<CornerMaskGroupSummary> {
        CornerMaskGroupSummary summary;
        summary.cornerBounds = cornerBounds;
        summary.readBounds = cornerBounds;
        summary.writeBounds = cornerBounds;
        for (const auto &child : maskGroup.children) {
            if (!child || child->referencedOutput || needsTransparentSource(child->compositingMode) ||
                child->transparentSourceClip.has_value()) {
                return std::nullopt;
            }
            if (const auto &childGroup = child->deferredGroup) {
                if (!child->compositesInParent && !subtreeHasConsumers(childGroup->context.instance)) {
                    continue;
                }
                const std::shared_ptr<Layer> childLayer = childGroup->layer.lock();
                const GroupTargetRelation childInfo = inspectDeferredGroup(*child, *childGroup, childLayer);
                if (childInfo.unboundedBarrier || (childInfo.readsTarget && !childInfo.readBounds)) {
                    return std::nullopt;
                }
                if (childInfo.writeBounds) {
                    summary.writeBounds = unitedPixelBounds(summary.writeBounds, *childInfo.writeBounds);
                }
                if (childInfo.readsTarget && childInfo.readBounds) {
                    summary.readBounds = unitedPixelBounds(summary.readBounds, *childInfo.readBounds);
                }
                summary.childProducers.push_back(childGroup->context.instance);
                summary.childProducers.insert(
                    summary.childProducers.end(),
                    childInfo.nestedProducers.begin(),
                    childInfo.nestedProducers.end()
                );
                if (childGroup->capturesBackdrop) {
                    const auto &state = scene_.backdropState(childGroup->context.instance);
                    if (state && state->group) {
                        summary.childBackdropGroups.push_back(state->group.get());
                    }
                }
                summary.childBackdropGroups.insert(
                    summary.childBackdropGroups.end(),
                    childInfo.nestedBackdropGroups.begin(),
                    childInfo.nestedBackdropGroups.end()
                );
                continue;
            }
            if (child->state == RenderState::Failed && child->encoding.kind == RenderContentKind::Color) {
                const auto bounds = targetPixelBoundsForRect(child->frame, translation, surfaceOrigin, renderScale, 1);
                if (!bounds) {
                    return std::nullopt;
                }
                summary.writeBounds = unitedPixelBounds(summary.writeBounds, *bounds);
                continue;
            }
            if (!child->compositesInParent || child->state != RenderState::Ready) {
                continue;
            }
            if (child->encoding.kind != RenderContentKind::Color) {
                return std::nullopt;
            }
            const auto bounds = targetPixelBoundsForRect(child->frame, translation, surfaceOrigin, renderScale, 1);
            if (!bounds) {
                return std::nullopt;
            }
            summary.writeBounds = unitedPixelBounds(summary.writeBounds, *bounds);
        }
        return summary;
    };

    std::vector<bool> wavefrontDone(contents.size(), false);
    const uint64_t targetArea = static_cast<uint64_t>(targetWidth) * static_cast<uint64_t>(targetHeight);
    const PixelBounds targetBounds{0, 0, static_cast<int32_t>(targetWidth), static_cast<int32_t>(targetHeight)};
    const bool allowsLocalVibrantClusters = localClusterDepth_ == 0 && !backend.supportsProgrammableBlending() &&
        capturesTarget && !capturesPreviousContents && atOrigin &&
        targetWidth >= 256 && targetHeight >= 256 && targetArea >= uint64_t(256) * 256;
    std::vector<size_t> nextDestinationSample;
    if (allowsLocalVibrantClusters) {
        nextDestinationSample.assign(contents.size(), contents.size());
        size_t next = contents.size();
        for (size_t i = contents.size(); i > 0; --i) {
            const size_t current = i - 1;
            nextDestinationSample[current] = next;
            const auto &entry = contents[current];
            if (entry && entry->deferredGroup && entry->deferredGroup->capturesBackdrop &&
                !entry->deferredGroup->masksCorners && !entry->deferredGroup->projection &&
                entry->compositesInParent && filtersBackdropInPlace(*entry->deferredGroup)) {
                next = current;
            }
        }
    }

    const auto fullDestinationSampleBounds = [&](const DeferredGroup &group,
                                                 const GroupTargetRelation &info) -> std::optional<PixelBounds> {
        if (!info.listCapture) {
            return std::nullopt;
        }
        PixelBounds bounds{};
        bool hasBounds = false;
        if (const auto region = fullCaptureRegion(group, *info.listCapture, renderScale)) {
            const Point texel = info.listCapture->texelOrigin();
            const int32_t x0 = static_cast<int32_t>(std::floor((*region)[0] - texel.x)) - 1;
            const int32_t y0 = static_cast<int32_t>(std::floor((*region)[1] - texel.y)) - 1;
            const int32_t x1 = static_cast<int32_t>(std::ceil((*region)[2] - texel.x)) + 1;
            const int32_t y1 = static_cast<int32_t>(std::ceil((*region)[3] - texel.y)) + 1;
            if (x1 > x0 && y1 > y0) {
                bounds = PixelBounds{x0, y0, x1 - x0, y1 - y0};
                hasBounds = true;
            }
        }
        if (info.writeBounds) {
            bounds = hasBounds ? unitedPixelBounds(bounds, *info.writeBounds) : *info.writeBounds;
            hasBounds = true;
        }
        if (!hasBounds) {
            return std::nullopt;
        }
        const PixelBounds clamped = intersectedPixelBounds(bounds, targetBounds);
        if (isEmptyPixelBounds(clamped)) {
            return std::nullopt;
        }
        return clamped;
    };

    const auto tryLocalVibrantCluster = [&](size_t seedIndex,
                                            ContentList seedEntries,
                                            PixelBounds seedBounds,
                                            bool seedIsVibrant) -> bool {
        if (!allowsLocalVibrantClusters || seedEntries.empty()) {
            return false;
        }
        constexpr size_t kMaxLookahead = 128;
        constexpr size_t kMaxClusterEntries = 64;
        const size_t limit = std::min(contents.size(), seedIndex + 1 + kMaxLookahead);
        if (nextDestinationSample[seedIndex] >= limit) {
            return false;
        }
        PixelBounds clusterBounds = intersectedPixelBounds(seedBounds, targetBounds);
        if (isEmptyPixelBounds(clusterBounds)) {
            return false;
        }
        if (static_cast<uint64_t>(clusterBounds.width) * static_cast<uint64_t>(clusterBounds.height) * 3 > targetArea) {
            return false;
        }

        ContentList clusterEntries = std::move(seedEntries);
        std::vector<size_t> clusterIndices;
        size_t vibrantCount = seedIsVibrant ? 1 : 0;
        std::vector<PixelBounds> skippedWrites;
        std::vector<PixelBounds> skippedReads;
        size_t skippedWritesAtLastJoin = 0;
        size_t skippedReadsAtLastJoin = 0;
        std::unordered_set<size_t> skippedProducers;
        std::unordered_set<const BackdropGroup *> skippedBackdropGroups;

        for (size_t lookahead = seedIndex + 1;
             lookahead < limit && clusterEntries.size() < kMaxClusterEntries;
             ++lookahead) {
            if (wavefrontDone[lookahead]) {
                continue;
            }
            const auto &candidate = contents[lookahead];
            if (!candidate || candidate->referencedOutput ||
                needsTransparentSource(candidate->compositingMode) ||
                candidate->transparentSourceClip.has_value()) {
                break;
            }
            if (const auto &candidateGroup = candidate->deferredGroup) {
                if (candidateGroup->masksCorners) {
                    const auto maskBounds =
                        targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 2);
                    const auto summary = maskBounds
                        ? inspectCornerMaskGroup(*candidateGroup, *maskBounds)
                        : std::nullopt;
                    if (!summary || intersectsBounds(summary->readBounds, clusterBounds) ||
                        intersectsBounds(summary->writeBounds, clusterBounds)) {
                        break;
                    }
                    skippedWrites.push_back(summary->writeBounds);
                    skippedReads.push_back(summary->readBounds);
                    skippedProducers.insert(summary->childProducers.begin(), summary->childProducers.end());
                    skippedBackdropGroups.insert(
                        summary->childBackdropGroups.begin(),
                        summary->childBackdropGroups.end()
                    );
                    continue;
                }
                if (!candidate->compositesInParent && !subtreeHasConsumers(candidateGroup->context.instance)) {
                    continue;
                }
                const std::shared_ptr<Layer> candidateLayer = candidateGroup->layer.lock();
                const GroupTargetRelation candidateInfo =
                    inspectDeferredGroup(*candidate, *candidateGroup, candidateLayer);
                if (candidateInfo.unboundedBarrier ||
                    (candidateInfo.readsTarget && !candidateInfo.readBounds)) {
                    break;
                }
                if (candidateInfo.samplesDestination && !retainedEarly.contains(candidateGroup.get()) &&
                    !candidateInfo.directComposition && !candidateInfo.inPass) {
                    const auto candidateBounds = fullDestinationSampleBounds(*candidateGroup, candidateInfo);
                    if (candidateBounds && intersectsBounds(*candidateBounds, clusterBounds)) {
                        const PixelBounds proposed = unitedPixelBounds(clusterBounds, *candidateBounds);
                        const uint64_t proposedArea =
                            static_cast<uint64_t>(proposed.width) * static_cast<uint64_t>(proposed.height);
                        bool blocked = proposedArea * 3 > targetArea ||
                            groupDependsOnSkippedProducer(*candidateGroup, candidateInfo, skippedProducers) ||
                            groupUsesSkippedBackdrop(*candidateGroup, candidateInfo, skippedBackdropGroups) ||
                            intersectsAny(proposed, skippedWrites) ||
                            intersectsAny(proposed, skippedReads);
                        if (blocked) {
                            break;
                        }
                        clusterBounds = proposed;
                        clusterEntries.push_back(candidate);
                        clusterIndices.push_back(lookahead);
                        skippedWritesAtLastJoin = skippedWrites.size();
                        skippedReadsAtLastJoin = skippedReads.size();
                        ++vibrantCount;
                        continue;
                    }
                }
                if ((candidateInfo.writeBounds && intersectsBounds(*candidateInfo.writeBounds, clusterBounds)) ||
                    (candidateInfo.readsTarget && candidateInfo.readBounds &&
                        intersectsBounds(*candidateInfo.readBounds, clusterBounds))) {
                    break;
                }
                if (candidateInfo.writeBounds) {
                    skippedWrites.push_back(*candidateInfo.writeBounds);
                }
                if (candidateInfo.readsTarget && candidateInfo.readBounds) {
                    skippedReads.push_back(*candidateInfo.readBounds);
                }
                recordGroupDependencies(*candidateGroup, candidateInfo, skippedProducers, skippedBackdropGroups);
                continue;
            }
            if (candidate->state == RenderState::Failed && candidate->encoding.kind == RenderContentKind::Color) {
                const auto bounds = targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 1);
                if (!bounds || intersectsBounds(*bounds, clusterBounds)) {
                    break;
                }
                skippedWrites.push_back(*bounds);
                continue;
            }
            if (!candidate->compositesInParent || candidate->state != RenderState::Ready ||
                candidate->encoding.kind != RenderContentKind::Color) {
                continue;
            }
            if (!occluded.empty() && occluded[lookahead]) {
                continue;
            }
            const auto bounds = targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 1);
            if (!bounds) {
                break;
            }
            const PixelBounds clamped = intersectedPixelBounds(*bounds, targetBounds);
            if (isEmptyPixelBounds(clamped)) {
                continue;
            }
            if (intersectsBounds(clamped, clusterBounds)) {
                const PixelBounds proposed = unitedPixelBounds(clusterBounds, clamped);
                const uint64_t currentArea =
                    static_cast<uint64_t>(clusterBounds.width) * static_cast<uint64_t>(clusterBounds.height);
                const uint64_t proposedArea =
                    static_cast<uint64_t>(proposed.width) * static_cast<uint64_t>(proposed.height);
                const uint64_t growthCap = std::max<uint64_t>(currentArea * 2, uint64_t(256) * 256);
                if (proposedArea > growthCap || proposedArea * 3 > targetArea ||
                    intersectsAny(proposed, skippedWrites) || intersectsAny(proposed, skippedReads)) {
                    break;
                }
                clusterBounds = proposed;
                clusterEntries.push_back(candidate);
                clusterIndices.push_back(lookahead);
                skippedWritesAtLastJoin = skippedWrites.size();
                skippedReadsAtLastJoin = skippedReads.size();
                continue;
            }
            skippedWrites.push_back(clamped);
        }

        const size_t minimumVibrants = seedIsVibrant ? 2 : 1;
        if (vibrantCount < minimumVibrants) {
            return false;
        }
        skippedWrites.resize(skippedWritesAtLastJoin);
        skippedReads.resize(skippedReadsAtLastJoin);

        // Pad and align the destination origin to even pixels so 2x2 fragment quad derivatives
        // (`fwidth`) match full-target rendering bit-for-bit.
        const auto alignRegion = [&](int32_t pad) -> std::optional<PixelBounds> {
            int32_t x0 = std::max<int32_t>(0, clusterBounds.x - pad);
            int32_t y0 = std::max<int32_t>(0, clusterBounds.y - pad);
            const int32_t x1 = std::min<int32_t>(static_cast<int32_t>(targetWidth), clusterBounds.x + clusterBounds.width + pad);
            const int32_t y1 = std::min<int32_t>(static_cast<int32_t>(targetHeight), clusterBounds.y + clusterBounds.height + pad);
            if (((static_cast<int32_t>(surfaceOrigin.x) + x0) & 1) != 0 && x0 > 0) {
                --x0;
            }
            if (((static_cast<int32_t>(surfaceOrigin.y) + y0) & 1) != 0 && y0 > 0) {
                --y0;
            }
            if (x1 <= x0 || y1 <= y0) {
                return std::nullopt;
            }
            const PixelBounds result{x0, y0, x1 - x0, y1 - y0};
            if (static_cast<uint64_t>(result.width) * static_cast<uint64_t>(result.height) * 3 > targetArea) {
                return std::nullopt;
            }
            if (intersectsAny(result, skippedWrites) || intersectsAny(result, skippedReads)) {
                return std::nullopt;
            }
            return result;
        };

        std::optional<PixelBounds> region = alignRegion(2);
        if (!region) {
            region = alignRegion(0);
        }
        if (!region) {
            return false;
        }

        const SurfaceRef localSurface = backend.acquireTargetSurface(
            static_cast<size_t>(region->width),
            static_cast<size_t>(region->height)
        );
        if (!localSurface) {
            return false;
        }

        if (loadAction == LoadAction::clear || pendingUnboundedWrite ||
            intersectsAny(*region, pendingTargetWrites)) {
            drawRun();
        }

        const BlitStep copyIn = BlitStep::copy(
            target,
            static_cast<uint32_t>(region->x),
            static_cast<uint32_t>(region->y),
            static_cast<uint32_t>(region->width),
            static_cast<uint32_t>(region->height),
            localSurface,
            0,
            0
        );
        if (!backend.copySurfaceRegion(copyIn)) {
            backend.releaseSurface(localSurface);
            return false;
        }

        const int32_t destMinX = static_cast<int32_t>(surfaceOrigin.x) + region->x;
        const int32_t destMinY = static_cast<int32_t>(surfaceOrigin.y) + region->y;
        const PixelEdges localEdges{destMinX, destMinY, destMinX + region->width, destMinY + region->height};
        CaptureTarget localCapture = {
            localSurface,
            targetPixelSize,
            Point{},
            true,
            localEdges,
            capture->destination()
        };
        const GroupSurfaceLayout localLayout{
            localSurface,
            {destMinX, destMinY},
            {static_cast<int32_t>(targetPixelSize.width), static_cast<int32_t>(targetPixelSize.height)}
        };
        DrawListRequest localRequest;
        localRequest.contents = &clusterEntries;
        localRequest.target = localSurface;
        localRequest.capture = &localCapture;
        localRequest.translation = translation;
        localRequest.capturesPreviousContents = false;
        localRequest.loadsTarget = true;
        {
            struct DepthGuard {
                uint32_t &depth;
                explicit DepthGuard(uint32_t &value) : depth(value) { ++depth; }
                ~DepthGuard() { --depth; }
            } guard(localClusterDepth_);
            backend.drawNestedList(localRequest, localLayout);
        }

        const BlitStep copyOut = BlitStep::copy(
            localSurface,
            0,
            0,
            static_cast<uint32_t>(region->width),
            static_cast<uint32_t>(region->height),
            target,
            static_cast<uint32_t>(region->x),
            static_cast<uint32_t>(region->y)
        );
        backend.copySurfaceRegion(copyOut);
        backend.releaseSurface(localSurface);
        for (const size_t joined : clusterIndices) {
            wavefrontDone[joined] = true;
        }
        return true;
    };

    const auto tryLocalClusterForGroupOutput = [&](size_t groupIndex,
                                                   const DeferredGroup &group,
                                                   const RenderContent &sourceEntry,
                                                   const std::shared_ptr<RenderContent> &output) -> bool {
        if (!allowsLocalVibrantClusters || !output || output->state != RenderState::Ready ||
            output->encoding.kind != RenderContentKind::Color || !sourceEntry.compositesInParent ||
            needsTransparentSource(sourceEntry.compositingMode) || sourceEntry.transparentSourceClip.has_value()) {
            return false;
        }
        const auto outputBounds = targetPixelBoundsForRect(output->frame, translation, surfaceOrigin, renderScale, 1);
        if (!outputBounds) {
            return false;
        }
        PixelBounds seedBounds = *outputBounds;
        std::shared_ptr<RenderContent> shadowCopy;
        if (group.shadow) {
            if (needsTransparentSource(group.shadow->compositingMode)) {
                return false;
            }
            const auto shadowBounds =
                targetPixelBoundsForRect(group.shadow->frame, translation, surfaceOrigin, renderScale, 1);
            if (!shadowBounds) {
                return false;
            }
            seedBounds = unitedPixelBounds(seedBounds, *shadowBounds);
            shadowCopy = std::make_shared<RenderContent>(*group.shadow);
            copyRoundedClips(sourceEntry, *shadowCopy);
        }
        auto outputCopy = std::make_shared<RenderContent>(*output);
        copyRoundedClips(sourceEntry, *outputCopy);
        ContentList seedEntries;
        if (shadowCopy && !group.shadowAfter) {
            seedEntries.push_back(shadowCopy);
        }
        seedEntries.push_back(outputCopy);
        if (shadowCopy && group.shadowAfter) {
            seedEntries.push_back(shadowCopy);
        }
        return tryLocalVibrantCluster(groupIndex, std::move(seedEntries), seedBounds, false);
    };
    const auto buildAccumulatedCapture = [&](const DeferredGroup &group,
                                             const std::shared_ptr<Layer> &groupLayer,
                                             size_t entryIndex,
                                             CaptureTarget &outCapture) -> bool {
        if (metrics) {
            metrics->accumulatedCaptures += 1;
            const auto &owner = scene_.layers()[context.instance];
            if (owner->geometryTransform() != Transform3D{} && !dynamic_cast<const PortalLayer *>(owner.get())) {
                metrics->transformedContainerAccumulatedCaptures += 1;
            }
        }
        backend.endPass();
        // The accumulator holds what is held beneath the list: the whole target, or a backdrop
        // group's capture surface's rect. Bounded accumulation holds only the union of the regions the captures read from it, this group's,
        // its members' drawn with it and its children's, laid out as a capture surface whose
        // origin is that union's corner.
        PixelEdges held = capture->groupSurface
            ? capture->surfaceRect
            : PixelEdges{0, 0, (int32_t)capture->pixelSize.width, (int32_t)capture->pixelSize.height};
        bool bounded = false;
        if (const auto region = accumulatorRegion(group, *capture, backend.context().renderScale)) {
            const PixelEdges read = {(int32_t)(*region)[0], (int32_t)(*region)[1], (int32_t)(*region)[2], (int32_t)(*region)[3]};
            const PixelEdges clipped = {std::max(read.minX, held.minX), std::max(read.minY, held.minY),
                std::min(read.maxX, held.maxX), std::min(read.maxY, held.maxY)};
            if (clipped.maxX > clipped.minX && clipped.maxY > clipped.minY) {
                held = clipped;
                bounded = true;
            }
        }
        const SurfaceRef accumulated = backend.acquireDrawableSurface(
            (size_t)(held.maxX - held.minX), (size_t)(held.maxY - held.minY)
        );
        if (!accumulated) {
            return false;
        }
        const size_t captureWidth = allocatedWidth(capture->surface);
        const size_t captureHeight = allocatedHeight(capture->surface);
        auto background = std::make_shared<RenderContent>();
        background->surface = capture->surface;
        // The capture's pixels over the held rect, which every read of the accumulator lies in.
        const double heldX = held.minX;
        const double heldY = held.minY;
        const double heldWidth = held.maxX - held.minX;
        const double heldHeight = held.maxY - held.minY;
        const Point heldTexel = capture->texelOrigin();
        background->frame = {heldX / renderScale, heldY / renderScale, heldWidth / renderScale, heldHeight / renderScale};
        background->atlasRect = background->sampleRect = {(heldX - heldTexel.x) / captureWidth,
            (heldY - heldTexel.y) / captureHeight, heldWidth / captureWidth, heldHeight / captureHeight};
        background->opacity = 1;
        auto preceding = std::make_shared<RenderContent>();
        preceding->surface = target;
        preceding->frame = {capture->offset.x - translation.x, capture->offset.y - translation.y,
            targetWidth / renderScale, targetHeight / renderScale};
        preceding->atlasRect = preceding->sampleRect = {0, 0, 1, 1};
        preceding->opacity = 1;
        const bool surfaceLayout = capture->groupSurface || bounded;
        CaptureTarget accumulatedLayout = {accumulated, capture->pixelSize, Point{}, surfaceLayout, held};
        std::optional<GroupSurfaceLayout> layout;
        if (surfaceLayout) {
            layout = GroupSurfaceLayout{accumulated, {held.minX, held.minY},
                {(int32_t)capture->pixelSize.width, (int32_t)capture->pixelSize.height}};
        }
        std::optional<AttributionScope> attribution;
        attribution.emplace(recorder_, RenderPassReason::backdrop, groupLayer.get());
        const size_t firstPass = metrics ? metrics->passes.size() : 0;
        const ContentList accumulatorContents{background, preceding};
        DrawListRequest nested;
        nested.contents = &accumulatorContents;
        nested.target = accumulated;
        nested.capture = surfaceLayout ? &accumulatedLayout : nullptr;
        backend.drawNestedList(nested, layout);
        if (metrics && metrics->recordsPasses) {
            backend.traceAccumulatedCapture(group, *capture, firstPass, entryIndex, accumulated, held);
        }
        attribution.reset();
        outCapture = {accumulated, capture->pixelSize, capture->offset, surfaceLayout, held, capture->destination()};
        return true;
    };

    const auto runWavefront = [&](size_t triggerIndex) {
        if (backend.hasOpenPass() || pendingUnboundedWrite) {
            return;
        }
        std::vector<PixelBounds> skippedWrites;
        std::vector<PixelBounds> skippedReads;
        std::unordered_set<size_t> skippedProducers;
        std::unordered_set<const BackdropGroup *> skippedBackdropGroups;

        const auto recordSkippedGroup = [&](const GroupTargetRelation &info, const DeferredGroup &skippedGroup) {
            if (info.writeBounds) {
                skippedWrites.push_back(*info.writeBounds);
            }
            if (info.readsTarget && info.readBounds) {
                skippedReads.push_back(*info.readBounds);
            }
            recordGroupDependencies(skippedGroup, info, skippedProducers, skippedBackdropGroups);
        };

        constexpr uint64_t kWavefrontBytes = uint64_t(1) << 26;
        constexpr size_t kMaxLookahead = 512;
        uint64_t wavefrontBytes = 0;
        const size_t limit = std::min(contents.size(), triggerIndex + 1 + kMaxLookahead);
        for (size_t lookahead = triggerIndex + 1; lookahead < limit; ++lookahead) {
            if (wavefrontDone[lookahead]) {
                continue;
            }
            const auto &candidate = contents[lookahead];
            if (!candidate || candidate->referencedOutput) {
                break;
            }
            if (needsTransparentSource(candidate->compositingMode) || candidate->transparentSourceClip.has_value()) {
                break;
            }
            if (const auto &candidateGroup = candidate->deferredGroup) {
                if (candidateGroup->masksCorners) {
                    const auto maskBounds =
                        targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 2);
                    const auto summary = maskBounds
                        ? inspectCornerMaskGroup(*candidateGroup, *maskBounds)
                        : std::nullopt;
                    if (!summary) {
                        break;
                    }
                    skippedWrites.push_back(summary->writeBounds);
                    skippedReads.push_back(summary->readBounds);
                    skippedProducers.insert(summary->childProducers.begin(), summary->childProducers.end());
                    skippedBackdropGroups.insert(
                        summary->childBackdropGroups.begin(),
                        summary->childBackdropGroups.end()
                    );
                    continue;
                }
                if (!candidate->compositesInParent && !subtreeHasConsumers(candidateGroup->context.instance)) {
                    continue;
                }
                const std::shared_ptr<Layer> candidateLayer = candidateGroup->layer.lock();
                const GroupTargetRelation candidateInfo = inspectDeferredGroup(*candidate, *candidateGroup, candidateLayer);
                const bool candidateTargetUntouched =
                    loadAction == LoadAction::clear && batcher.batches().empty() && !backend.hasOpenPass();
                const bool candidateReadsCurrentTarget =
                    candidateInfo.readsTarget && !(candidateInfo.accumulatesCapture && candidateTargetUntouched);
                if (candidateInfo.unboundedBarrier ||
                    (candidateReadsCurrentTarget && (!candidateInfo.readBounds || loadAction != LoadAction::load))) {
                    break;
                }
                if (retainedEarly.contains(candidateGroup.get()) || candidateInfo.directComposition ||
                    candidateInfo.inPass) {
                    recordSkippedGroup(candidateInfo, *candidateGroup);
                    continue;
                }
                bool groupBlocked = groupDependsOnSkippedProducer(*candidateGroup, candidateInfo, skippedProducers) ||
                    groupUsesSkippedBackdrop(*candidateGroup, candidateInfo, skippedBackdropGroups);
                if (!groupBlocked && candidateReadsCurrentTarget) {
                    if (intersectsAny(*candidateInfo.readBounds, pendingTargetWrites) ||
                        intersectsAny(*candidateInfo.readBounds, skippedWrites)) {
                        groupBlocked = true;
                    }
                }
                if (!groupBlocked && candidateInfo.writeBounds) {
                    if (intersectsAny(*candidateInfo.writeBounds, skippedWrites) ||
                        intersectsAny(*candidateInfo.writeBounds, skippedReads)) {
                        groupBlocked = true;
                    }
                }
                if (groupBlocked || wavefrontBytes >= kWavefrontBytes) {
                    recordSkippedGroup(candidateInfo, *candidateGroup);
                    continue;
                }

                const uint64_t encodersBefore = metrics ? metrics->renderEncoders : 0;
                const uint64_t filtersBefore = metrics ? metrics->filterApplications : 0;
                CaptureTarget candidateAccumulated;
                const CaptureTarget *candidateCapture = candidateInfo.listCapture;
                if (candidateInfo.accumulatesCapture && !candidateTargetUntouched) {
                    if (!buildAccumulatedCapture(*candidateGroup, candidateLayer, lookahead, candidateAccumulated)) {
                        recordSkippedGroup(candidateInfo, *candidateGroup);
                        continue;
                    }
                    candidateCapture = &candidateAccumulated;
                }
                const bool candidateSamplesCaptureDirectly = !candidateInfo.samplesDestination &&
                    candidateGroup->capturesBackdrop && candidateCapture && candidateCapture->surface &&
                    !sameSurface(candidateCapture->surface, target) && !candidateGroup->projection &&
                    !groupDrawsChildren(*candidateGroup) && !candidateGroup->meshToList && !candidateGroup->masked &&
                    canSampleCaptureDirectly(*candidateGroup) &&
                    fullCaptureRegion(*candidateGroup, *candidateCapture, renderScale).has_value();
                if (candidateGroup->capturesBackdrop && candidateCapture && !candidateGroup->projection &&
                    !candidateInfo.samplesDestination && !candidateSamplesCaptureDirectly) {
                    captureBackdrop(*candidateGroup, *candidateCapture, backend);
                }
                auto output = drawDeferredGroup(
                    candidateGroup,
                    candidateCapture,
                    target,
                    candidateInfo.samplesDestination || candidateSamplesCaptureDirectly,
                    backend
                );
                if (candidateAccumulated.surface) {
                    if (output && output->surface && sameSurface(output->surface, candidateAccumulated.surface)) {
                        output->pooled = true;
                    } else {
                        backend.releaseSurface(candidateAccumulated.surface);
                    }
                }
                if (output && output->surface) {
                    wavefrontBytes += backend.allocatedBytes(output->surface);
                }
                appendGroupOutput(*candidateGroup, *candidate, output);
                if (backend.tracesGroups() && candidateLayer) {
                    backend.traceGroup(*candidateGroup, accumulates, encodersBefore, filtersBefore, false);
                }
                wavefrontDone[lookahead] = true;
                continue;
            }
            if (candidate->state == RenderState::Failed && candidate->encoding.kind == RenderContentKind::Color) {
                const auto bounds = targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 1);
                if (!bounds) {
                    break;
                }
                skippedWrites.push_back(*bounds);
                continue;
            }
            if (!candidate->compositesInParent || candidate->state != RenderState::Ready) {
                continue;
            }
            if (candidate->encoding.kind != RenderContentKind::Color) {
                continue;
            }
            if (!occluded.empty() && occluded[lookahead]) {
                continue;
            }
            const auto bounds = targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 1);
            if (!bounds) {
                break;
            }
            skippedWrites.push_back(*bounds);
        }
    };

    for (size_t index = 0; index < contents.size(); ++index) {
        if (wavefrontDone[index]) {
            continue;
        }
        auto content = contents[index];
        if (content->referencedOutput) {
            drawRun();
            content = resolvedOutput(content, rendererIdentity_, [&backend]() {
                return backend.errorSurface();
            });
            if (!content) {
                continue;
            }
        }
        if (auto group = content->deferredGroup) {
            if (group->masksCorners) {
                // The mask copies the destination's corners as drawn so far.
                drawRun();
                if (auto firstPrepared = prepareBatchableCornerMaskGroup(*group, request, backend)) {
                    if (const auto firstSummary = inspectCornerMaskGroup(*group, firstPrepared->cornerBounds)) {
                        std::vector<PreparedCornerMaskGroup> batch;
                        std::vector<CornerMaskGroupSummary> accepted;
                        std::vector<size_t> batchIndices;
                        batch.push_back(std::move(*firstPrepared));
                        accepted.push_back(*firstSummary);
                        batchIndices.push_back(index);

                        std::vector<PixelBounds> skippedWrites;
                        std::vector<PixelBounds> skippedReads;
                        std::unordered_set<size_t> skippedProducers;
                        std::unordered_set<const BackdropGroup *> skippedBackdropGroups;
                        constexpr size_t kMaxMaskBatch = 64;
                        constexpr size_t kMaxLookahead = 512;
                        const size_t limit = std::min(contents.size(), index + 1 + kMaxLookahead);
                        for (size_t lookahead = index + 1; lookahead < limit && batch.size() < kMaxMaskBatch; ++lookahead) {
                            if (wavefrontDone[lookahead]) {
                                continue;
                            }
                            const auto &candidate = contents[lookahead];
                            if (!candidate || candidate->referencedOutput ||
                                needsTransparentSource(candidate->compositingMode) ||
                                candidate->transparentSourceClip.has_value()) {
                                break;
                            }
                            if (const auto &candidateGroup = candidate->deferredGroup) {
                                if (candidateGroup->masksCorners) {
                                    auto prepared = prepareBatchableCornerMaskGroup(*candidateGroup, request, backend);
                                    std::optional<PixelBounds> fallbackCornerBounds;
                                    if (!prepared) {
                                        fallbackCornerBounds = targetPixelBoundsForRect(
                                            candidate->frame, translation, surfaceOrigin, renderScale, 2
                                        );
                                    }
                                    const std::optional<PixelBounds> cornerBounds = prepared
                                        ? std::optional<PixelBounds>(prepared->cornerBounds)
                                        : fallbackCornerBounds;
                                    const auto summary = cornerBounds
                                        ? inspectCornerMaskGroup(*candidateGroup, *cornerBounds)
                                        : std::nullopt;
                                    if (!summary) {
                                        break;
                                    }
                                    bool blocked = !prepared.has_value();
                                    if (!blocked && !skippedProducers.empty()) {
                                        for (const size_t childProducer : summary->childProducers) {
                                            if (nodeDependsOnSkippedProducer(childProducer, skippedProducers)) {
                                                blocked = true;
                                                break;
                                            }
                                        }
                                    }
                                    if (!blocked) {
                                        for (const BackdropGroup *bg : summary->childBackdropGroups) {
                                            if (skippedBackdropGroups.contains(bg)) {
                                                blocked = true;
                                                break;
                                            }
                                        }
                                    }
                                    if (!blocked &&
                                        (intersectsAny(summary->readBounds, skippedWrites) ||
                                            intersectsAny(summary->writeBounds, skippedWrites) ||
                                            intersectsAny(summary->writeBounds, skippedReads))) {
                                        blocked = true;
                                    }
                                    if (!blocked) {
                                        for (const auto &prior : accepted) {
                                            if (intersectsBounds(summary->cornerBounds, prior.writeBounds) ||
                                                intersectsBounds(prior.cornerBounds, summary->readBounds) ||
                                                intersectsBounds(prior.cornerBounds, summary->writeBounds) ||
                                                intersectsBounds(prior.writeBounds, summary->writeBounds)) {
                                                blocked = true;
                                                break;
                                            }
                                        }
                                    }
                                    if (blocked) {
                                        skippedWrites.push_back(summary->writeBounds);
                                        skippedReads.push_back(summary->readBounds);
                                        skippedProducers.insert(
                                            summary->childProducers.begin(),
                                            summary->childProducers.end()
                                        );
                                        skippedBackdropGroups.insert(
                                            summary->childBackdropGroups.begin(),
                                            summary->childBackdropGroups.end()
                                        );
                                        continue;
                                    }
                                    batch.push_back(std::move(*prepared));
                                    accepted.push_back(*summary);
                                    batchIndices.push_back(lookahead);
                                    continue;
                                }
                                if (!candidate->compositesInParent && !subtreeHasConsumers(candidateGroup->context.instance)) {
                                    continue;
                                }
                                const std::shared_ptr<Layer> candidateLayer = candidateGroup->layer.lock();
                                const GroupTargetRelation candidateInfo =
                                    inspectDeferredGroup(*candidate, *candidateGroup, candidateLayer);
                                if (candidateInfo.unboundedBarrier ||
                                    (candidateInfo.readsTarget && !candidateInfo.readBounds)) {
                                    break;
                                }
                                if (candidateInfo.writeBounds) {
                                    skippedWrites.push_back(*candidateInfo.writeBounds);
                                }
                                if (candidateInfo.readsTarget && candidateInfo.readBounds) {
                                    skippedReads.push_back(*candidateInfo.readBounds);
                                }
                                recordGroupDependencies(*candidateGroup, candidateInfo, skippedProducers, skippedBackdropGroups);
                                continue;
                            }
                            if (candidate->state == RenderState::Failed &&
                                candidate->encoding.kind == RenderContentKind::Color) {
                                const auto bounds =
                                    targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 1);
                                if (!bounds) {
                                    break;
                                }
                                skippedWrites.push_back(*bounds);
                                continue;
                            }
                            if (!candidate->compositesInParent || candidate->state != RenderState::Ready) {
                                continue;
                            }
                            if (candidate->encoding.kind != RenderContentKind::Color) {
                                continue;
                            }
                            if (!occluded.empty() && occluded[lookahead]) {
                                continue;
                            }
                            const auto bounds =
                                targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 1);
                            if (!bounds) {
                                break;
                            }
                            skippedWrites.push_back(*bounds);
                        }
                        if (batch.size() >= 2) {
                            executeCornerMaskedBatch(batch, request, backend, consumed);
                            for (size_t batchItem = 1; batchItem < batchIndices.size(); ++batchItem) {
                                wavefrontDone[batchIndices[batchItem]] = true;
                            }
                            continue;
                        }
                    }
                }
                drawCornerMaskedGroup(content, request, backend, consumed);
                continue;
            }
            // A group that neither composites in its parent nor feeds a consumer anywhere in its
            // subtree has no observable result: nothing is encoded for it.
            if (!content->compositesInParent && !subtreeHasConsumers(group->context.instance)) {
                continue;
            }
            if (const auto early = retainedEarly.find(group.get()); early != retainedEarly.end()) {
                if (tryLocalClusterForGroupOutput(index, *group, *content, early->second)) {
                    continue;
                }
                appendGroupOutput(*group, *content, early->second);
                continue;
            }
            const std::shared_ptr<Layer> groupLayer = group->layer.lock();
            const GroupTargetRelation groupInfo = inspectDeferredGroup(*content, *group, groupLayer);
            const bool directComposition = groupInfo.directComposition;
            const bool inPass = groupInfo.inPass;
            if (allowsLocalVibrantClusters && groupInfo.samplesDestination && !directComposition && !inPass &&
                !groupInfo.unboundedBarrier) {
                if (const auto seedBounds = fullDestinationSampleBounds(*group, groupInfo)) {
                    if (tryLocalVibrantCluster(index, ContentList{content}, *seedBounds, true)) {
                        continue;
                    }
                }
            }
            const uint64_t encodersBefore = metrics ? metrics->renderEncoders : 0;
            const uint64_t filtersBefore = metrics ? metrics->filterApplications : 0;
            if (backend.supportsVibrantBatching() && groupInfo.samplesDestination && !directComposition && !inPass &&
                !groupInfo.unboundedBarrier && groupInfo.listCapture &&
                sameSurface(groupInfo.listCapture->surface, target)) {
                if (auto firstPrepared = prepareBatchableVibrantGroup(
                        index, content, *group, *groupInfo.listCapture, groupInfo.readBounds, groupInfo.writeBounds, renderScale
                    )) {
                    const bool firstNeedsFlush = loadAction == LoadAction::clear || backend.hasOpenPass() ||
                        pendingUnboundedWrite || !groupInfo.readBounds.has_value() ||
                        intersectsAny(*groupInfo.readBounds, pendingTargetWrites);
                    std::vector<PreparedVibrantGroup> batch;
                    batch.push_back(std::move(*firstPrepared));
                    std::vector<PixelBounds> acceptedWrites;
                    if (groupInfo.writeBounds) {
                        acceptedWrites.push_back(*groupInfo.writeBounds);
                    }
                    std::vector<PixelBounds> skippedWrites;
                    std::vector<PixelBounds> skippedReads;
                    std::unordered_set<size_t> skippedProducers;
                    std::unordered_set<const BackdropGroup *> skippedBackdropGroups;
                    constexpr size_t kMaxVibrantBatch = 64;
                    constexpr size_t kMaxLookahead = 512;
                    const size_t limit = std::min(contents.size(), index + 1 + kMaxLookahead);
                    for (size_t lookahead = index + 1;
                         lookahead < limit && batch.size() < kMaxVibrantBatch;
                         ++lookahead) {
                        if (wavefrontDone[lookahead]) {
                            continue;
                        }
                        const auto &candidate = contents[lookahead];
                        if (!candidate || candidate->referencedOutput ||
                            needsTransparentSource(candidate->compositingMode) ||
                            candidate->transparentSourceClip.has_value()) {
                            break;
                        }
                        if (const auto &candidateGroup = candidate->deferredGroup) {
                            if (candidateGroup->masksCorners) {
                                const auto maskBounds =
                                    targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 2);
                                const auto summary = maskBounds
                                    ? inspectCornerMaskGroup(*candidateGroup, *maskBounds)
                                    : std::nullopt;
                                if (!summary) {
                                    break;
                                }
                                skippedWrites.push_back(summary->writeBounds);
                                skippedReads.push_back(summary->readBounds);
                                skippedProducers.insert(summary->childProducers.begin(), summary->childProducers.end());
                                skippedBackdropGroups.insert(
                                    summary->childBackdropGroups.begin(),
                                    summary->childBackdropGroups.end()
                                );
                                continue;
                            }
                            if (!candidate->compositesInParent && !subtreeHasConsumers(candidateGroup->context.instance)) {
                                continue;
                            }
                            const std::shared_ptr<Layer> candidateLayer = candidateGroup->layer.lock();
                            const GroupTargetRelation candidateInfo =
                                inspectDeferredGroup(*candidate, *candidateGroup, candidateLayer);
                            if (candidateInfo.unboundedBarrier ||
                                (candidateInfo.readsTarget && !candidateInfo.readBounds)) {
                                break;
                            }
                            bool joined = false;
                            if (candidateInfo.samplesDestination && !candidateInfo.directComposition &&
                                !candidateInfo.inPass && !retainedEarly.contains(candidateGroup.get()) &&
                                candidateInfo.listCapture && sameSurface(candidateInfo.listCapture->surface, target)) {
                                bool blocked = groupDependsOnSkippedProducer(*candidateGroup, candidateInfo, skippedProducers) ||
                                    groupUsesSkippedBackdrop(*candidateGroup, candidateInfo, skippedBackdropGroups);
                                if (!blocked && candidateInfo.readsTarget) {
                                    if ((!firstNeedsFlush && intersectsAny(*candidateInfo.readBounds, pendingTargetWrites)) ||
                                        intersectsAny(*candidateInfo.readBounds, skippedWrites) ||
                                        intersectsAny(*candidateInfo.readBounds, acceptedWrites)) {
                                        blocked = true;
                                    }
                                }
                                if (!blocked && candidateInfo.writeBounds) {
                                    if (intersectsAny(*candidateInfo.writeBounds, skippedWrites) ||
                                        intersectsAny(*candidateInfo.writeBounds, skippedReads)) {
                                        blocked = true;
                                    }
                                }
                                if (!blocked) {
                                    if (auto prepared = prepareBatchableVibrantGroup(
                                            lookahead,
                                            candidate,
                                            *candidateGroup,
                                            *candidateInfo.listCapture,
                                            candidateInfo.readBounds,
                                            candidateInfo.writeBounds,
                                            renderScale
                                        )) {
                                        batch.push_back(std::move(*prepared));
                                        if (candidateInfo.writeBounds) {
                                            acceptedWrites.push_back(*candidateInfo.writeBounds);
                                        }
                                        joined = true;
                                    }
                                }
                            }
                            if (!joined) {
                                if (candidateInfo.writeBounds) {
                                    skippedWrites.push_back(*candidateInfo.writeBounds);
                                }
                                if (candidateInfo.readsTarget && candidateInfo.readBounds) {
                                    skippedReads.push_back(*candidateInfo.readBounds);
                                }
                                recordGroupDependencies(*candidateGroup, candidateInfo, skippedProducers, skippedBackdropGroups);
                            }
                            continue;
                        }
                        if (candidate->state == RenderState::Failed && candidate->encoding.kind == RenderContentKind::Color) {
                            const auto bounds =
                                targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 1);
                            if (!bounds) {
                                break;
                            }
                            skippedWrites.push_back(*bounds);
                            continue;
                        }
                        if (!candidate->compositesInParent || candidate->state != RenderState::Ready ||
                            candidate->encoding.kind != RenderContentKind::Color) {
                            continue;
                        }
                        if (!occluded.empty() && occluded[lookahead]) {
                            continue;
                        }
                        const auto bounds =
                            targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 1);
                        if (!bounds) {
                            break;
                        }
                        skippedWrites.push_back(*bounds);
                    }
                    if (batch.size() >= 2) {
                        if (firstNeedsFlush) {
                            drawRun();
                        }
                        ContentList batchOutputs;
                        if (executeVibrantBatch(batch, backend, batchOutputs, consumed)) {
                            for (size_t item = 0; item < batch.size(); ++item) {
                                appendGroupOutput(*batch[item].group, *batch[item].sourceEntry, batchOutputs[item]);
                                if (item > 0) {
                                    wavefrontDone[batch[item].listIndex] = true;
                                }
                                if (backend.tracesGroups() && batch[item].layer) {
                                    backend.traceGroup(*batch[item].group, accumulates, encodersBefore, filtersBefore, false);
                                }
                            }
                            if (!backend.hasOpenPass()) {
                                runWavefront(index);
                            }
                            continue;
                        }
                    }
                }
            }
            const bool targetUntouched =
                loadAction == LoadAction::clear && batcher.batches().empty() && !backend.hasOpenPass();
            const bool needsAccumulatedCapture = groupInfo.accumulatesCapture && !targetUntouched;
            if (directComposition) {
                drawRun();
            } else if (inPass) {
                if (loadAction == LoadAction::clear) {
                    drawRun();
                }
            } else if (!groupInfo.readsTarget) {
                if (backend.hasOpenPass()) {
                    drawRun();
                }
            } else if (!groupInfo.accumulatesCapture || !targetUntouched) {
                const bool needsFlush = loadAction == LoadAction::clear || backend.hasOpenPass() ||
                    pendingUnboundedWrite || !groupInfo.readBounds.has_value() ||
                    intersectsAny(*groupInfo.readBounds, pendingTargetWrites);
                if (needsFlush) {
                    drawRun();
                }
            }
            // A projected subtree or offscreen portal replay uses a transparent intermediate. Its
            // later backdrops must see both the destination and earlier local draws, while the
            // returned output remains transparent outside those draws. When nothing has been drawn
            // into this target yet, the capture beneath it already holds the accumulated pixels.
            // A backdrop-aware vibrant colour matrix reads the backdrop composited through every surface
            // beneath it, this list's own draws included: it
            // accumulates whatever list draws it.
            CaptureTarget accumulatedCapture;
            const CaptureTarget *groupCapture = groupInfo.listCapture;
            if (needsAccumulatedCapture) {
                if (!buildAccumulatedCapture(*group, groupLayer, index, accumulatedCapture)) {
                    return;
                }
                groupCapture = &accumulatedCapture;
            }
            const bool samplesCaptureDirectly = !groupInfo.samplesDestination && group->capturesBackdrop &&
                groupCapture && groupCapture->surface && !sameSurface(groupCapture->surface, target) &&
                !group->projection && !groupDrawsChildren(*group) && !group->meshToList && !group->masked &&
                canSampleCaptureDirectly(*group) &&
                fullCaptureRegion(*group, *groupCapture, renderScale).has_value();
            // The capture point: immediately before its first member drawn, a group is captured into its
            // buffer.
            if (group->capturesBackdrop && groupCapture && !group->projection &&
                !groupInfo.samplesDestination && !samplesCaptureDirectly) {
                captureBackdrop(*group, *groupCapture, backend);
            }
            if (backend.supportsMaterialBlurBatching() && group->capturesBackdrop && groupCapture &&
                !group->projection && !groupInfo.samplesDestination && !samplesCaptureDirectly && !inPass &&
                !groupInfo.unboundedBarrier && !accumulatedCapture.surface) {
                if (auto firstPrepared = prepareBatchableMaterialBlurGroup(index, content, *group, *groupCapture, renderScale)) {
                    const auto stageCountOf = [](const PreparedMaterialBlurGroup &entry) -> size_t {
                        return entry.item.blurSequence.passes.size() - entry.item.firstBlurPass;
                    };
                    const auto hasMatrixOf = [](const PreparedMaterialBlurGroup &entry) -> bool {
                        const auto *curve = std::get_if<LuminanceCurveMapDraw>(&entry.item.curveDraw.values);
                        return curve && curve->colorMatrix.has_value();
                    };
                    const size_t expectedStages = stageCountOf(*firstPrepared);
                    const bool expectedMatrix = hasMatrixOf(*firstPrepared);
                    std::vector<PreparedMaterialBlurGroup> batch;
                    batch.push_back(std::move(*firstPrepared));
                    std::vector<PixelBounds> skippedWrites;
                    std::vector<PixelBounds> skippedReads;
                    std::unordered_set<size_t> skippedProducers;
                    std::unordered_set<const BackdropGroup *> skippedBackdropGroups;
                    constexpr size_t kMaxMaterialBatch = 32;
                    constexpr size_t kMaxLookahead = 512;
                    const size_t limit = std::min(contents.size(), index + 1 + kMaxLookahead);
                    for (size_t lookahead = index + 1;
                         lookahead < limit && batch.size() < kMaxMaterialBatch;
                         ++lookahead) {
                        if (wavefrontDone[lookahead]) {
                            continue;
                        }
                        const auto &candidate = contents[lookahead];
                        if (!candidate || candidate->referencedOutput ||
                            needsTransparentSource(candidate->compositingMode) ||
                            candidate->transparentSourceClip.has_value()) {
                            break;
                        }
                        if (const auto &candidateGroup = candidate->deferredGroup) {
                            if (candidateGroup->masksCorners) {
                                const auto maskBounds =
                                    targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 2);
                                const auto summary = maskBounds
                                    ? inspectCornerMaskGroup(*candidateGroup, *maskBounds)
                                    : std::nullopt;
                                if (!summary) {
                                    break;
                                }
                                skippedWrites.push_back(summary->writeBounds);
                                skippedReads.push_back(summary->readBounds);
                                skippedProducers.insert(summary->childProducers.begin(), summary->childProducers.end());
                                skippedBackdropGroups.insert(
                                    summary->childBackdropGroups.begin(),
                                    summary->childBackdropGroups.end()
                                );
                                continue;
                            }
                            if (!candidate->compositesInParent && !subtreeHasConsumers(candidateGroup->context.instance)) {
                                continue;
                            }
                            const std::shared_ptr<Layer> candidateLayer = candidateGroup->layer.lock();
                            const GroupTargetRelation candidateInfo =
                                inspectDeferredGroup(*candidate, *candidateGroup, candidateLayer);
                            if (candidateInfo.unboundedBarrier ||
                                (candidateInfo.readsTarget && !candidateInfo.readBounds)) {
                                break;
                            }
                            bool joined = false;
                            if (candidateGroup->capturesBackdrop && !candidateGroup->projection &&
                                !candidateInfo.samplesDestination && !candidateInfo.inPass &&
                                !candidateInfo.readsTarget && !retainedEarly.contains(candidateGroup.get()) &&
                                candidateInfo.listCapture) {
                                bool blocked = groupDependsOnSkippedProducer(*candidateGroup, candidateInfo, skippedProducers) ||
                                    groupUsesSkippedBackdrop(*candidateGroup, candidateInfo, skippedBackdropGroups);
                                if (!blocked && candidateInfo.writeBounds) {
                                    if (intersectsAny(*candidateInfo.writeBounds, skippedWrites) ||
                                        intersectsAny(*candidateInfo.writeBounds, skippedReads)) {
                                        blocked = true;
                                    }
                                }
                                if (!blocked) {
                                    if (auto prepared = prepareBatchableMaterialBlurGroup(
                                            lookahead, candidate, *candidateGroup, *candidateInfo.listCapture, renderScale
                                        )) {
                                        if (stageCountOf(*prepared) == expectedStages &&
                                            hasMatrixOf(*prepared) == expectedMatrix) {
                                            batch.push_back(std::move(*prepared));
                                            joined = true;
                                        }
                                    }
                                }
                            }
                            if (!joined) {
                                if (candidateInfo.writeBounds) {
                                    skippedWrites.push_back(*candidateInfo.writeBounds);
                                }
                                if (candidateInfo.readsTarget && candidateInfo.readBounds) {
                                    skippedReads.push_back(*candidateInfo.readBounds);
                                }
                                recordGroupDependencies(*candidateGroup, candidateInfo, skippedProducers, skippedBackdropGroups);
                            }
                            continue;
                        }
                        if (candidate->state == RenderState::Failed && candidate->encoding.kind == RenderContentKind::Color) {
                            const auto bounds =
                                targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 1);
                            if (!bounds) {
                                break;
                            }
                            skippedWrites.push_back(*bounds);
                            continue;
                        }
                        if (!candidate->compositesInParent || candidate->state != RenderState::Ready ||
                            candidate->encoding.kind != RenderContentKind::Color) {
                            continue;
                        }
                        if (!occluded.empty() && occluded[lookahead]) {
                            continue;
                        }
                        const auto bounds =
                            targetPixelBoundsForRect(candidate->frame, translation, surfaceOrigin, renderScale, 1);
                        if (!bounds) {
                            break;
                        }
                        skippedWrites.push_back(*bounds);
                    }
                    if (batch.size() >= 2) {
                        ContentList batchOutputs;
                        if (executeMaterialBlurBatch(batch, backend, batchOutputs, consumed)) {
                            for (size_t item = 0; item < batch.size(); ++item) {
                                appendGroupOutput(*batch[item].group, *batch[item].sourceEntry, batchOutputs[item]);
                                if (item > 0) {
                                    wavefrontDone[batch[item].listIndex] = true;
                                }
                                if (backend.tracesGroups() && batch[item].layer) {
                                    backend.traceGroup(*batch[item].group, accumulates, encodersBefore, filtersBefore, false);
                                }
                            }
                            if (!backend.hasOpenPass()) {
                                runWavefront(index);
                            }
                            continue;
                        }
                    }
                }
            }
            if (directComposition) {
                // The clips its composite would have applied, which the in-place stage evaluates.
                group->compositeClips.clear();
                for (auto clip : content->roundedClips) {
                    clip.center = {clip.center.x + content->frame.origin.x, clip.center.y + content->frame.origin.y};
                    group->compositeClips.push_back(clip);
                }
            }
            auto output = drawDeferredGroup(
                group, groupCapture, target, groupInfo.samplesDestination || inPass || samplesCaptureDirectly, backend
            );
            if (accumulatedCapture.surface) {
                if (output && output->surface && sameSurface(output->surface, accumulatedCapture.surface)) {
                    // A group without local draws returns its capture: the accumulator is the output,
                    // consumed by the composite below.
                    output->pooled = true;
                } else {
                    // Read by the group's capture and draws, all recorded by now.
                    backend.releaseSurface(accumulatedCapture.surface);
                }
            }
            if (backend.tracesGroups() && groupLayer) {
                backend.traceGroup(*group, accumulates, encodersBefore, filtersBefore, directComposition);
            }
            if (tryLocalClusterForGroupOutput(index, *group, *content, output)) {
                continue;
            }
            appendGroupOutput(*group, *content, output);
            if (!directComposition && !inPass && !backend.hasOpenPass()) {
                runWavefront(index);
            }
            continue;
        }
        if (content->state == RenderState::Failed && content->encoding.kind == RenderContentKind::Color) {
            const SurfaceRef error = backend.errorSurface();
            if (sameSurface(content->surface, error)) {
                auto visible = std::make_shared<RenderContent>(*content);
                visible->state = RenderState::Ready;
                appendToBatcher(visible);
                continue;
            }
        }
        if (!content->compositesInParent || content->state != RenderState::Ready) {
            continue;
        }
        if (content->encoding.kind != RenderContentKind::Color) {
            // An element evaluated inline has no texels of its own, and a field consumed by a filter
            // is not composited directly as color.
            if (!content->surface) {
                continue;
            }
            const auto layer = content->layer.lock();
            bool readByFilter = false;
            for (const auto &binding : scene_.filterSources()) {
                readByFilter |= binding.source.get() == layer.get();
            }
            if (readByFilter) {
                continue;
            }
        }
        if (!occluded.empty() && occluded[index]) {
            if (content->pooled || content->maskDraw) {
                consumed.push_back(content);
            }
            if (metrics) {
                metrics->occludedEntries += 1;
            }
            // A later opaque fill replaces the entry's pixels, not the rest it clears.
            appendTransparentRest(*content, content->transparentSourceClip, content->frame, targetRect, batcher);
            if (needsTransparentSource(content->compositingMode)) {
                pendingUnboundedWrite = true;
            }
            continue;
        }
        if (allowsLocalVibrantClusters && content->encoding.kind == RenderContentKind::Color &&
            !needsTransparentSource(content->compositingMode) && !content->transparentSourceClip.has_value()) {
            if (const auto seedBounds = targetPixelBoundsForRect(content->frame, translation, surfaceOrigin, renderScale, 1)) {
                if (tryLocalVibrantCluster(index, ContentList{content}, *seedBounds, false)) {
                    continue;
                }
            }
        }
        appendToBatcher(content);
        appendTransparentRest(*content, content->transparentSourceClip, content->frame, targetRect, batcher);
        if (needsTransparentSource(content->compositingMode)) {
            pendingUnboundedWrite = true;
        }
        if (content->pooled || content->maskDraw) {
            consumed.push_back(content);
        }
    }
    drawRun();
    if (request.keptPassReleases) {
        // The caller returns them once it has ended the pass it resumes.
        request.keptPassReleases->insert(request.keptPassReleases->end(), consumed.begin(), consumed.end());
        return;
    }
    backend.endPass();
    for (const auto &content : consumed) {
        if (releasesConsumedSurface(*content)) {
            backend.releaseSurface(content->surface);
        }
        if (releasesConsumedMask(*content)) {
            backend.releaseSurface(content->maskDraw->surface);
        }
    }
}

} // namespace ipr::rendering
