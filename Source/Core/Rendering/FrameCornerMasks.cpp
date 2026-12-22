//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Diagnostics/Diagnostics.h"
#include "Rendering/ContinuousCorner.h"
#include "Rendering/DamageRegion.h"
#include "Rendering/FrameBuilder.h"
#include "Rendering/RectGeometry.h"
#include <algorithm>
#include <cmath>
#include <functional>

// Corner masks for rounded-clip containers: Core decides the route, captures, and finish quads;
// the backend draws them.

namespace ipr::rendering {

namespace {

/// `entry` with `clip` (centered in the list's points) on what it draws: on the entry itself, or on
/// the children of a group that draws them in place.
std::shared_ptr<RenderContent> entryWithRoundedClip(const std::shared_ptr<RenderContent> &entry, const RoundedClip &clip) {
    auto copy = std::make_shared<RenderContent>(*entry);
    if (const auto &group = entry->deferredGroup; group && group->drawsChildrenInPlace()) {
        auto clipped = std::make_shared<DeferredGroup>(*group);
        for (auto *children : {&clipped->children, &clipped->roundedChildren}) {
            for (auto &child : *children) {
                child = entryWithRoundedClip(child, clip);
            }
        }
        copy->deferredGroup = clipped;
        return copy;
    }
    if (copy->encoding.kind == RenderContentKind::Color) {
        appendRoundedClip(*copy, clip);
    }
    return copy;
}

/// Whether drawing `contents` keeps the destination's pass: composites only, none a group, a
/// pending capture or another layer's output, which encode passes of their own first.
bool drawsWithinThePass(const ContentList &contents) {
    return std::all_of(contents.begin(), contents.end(), [](const auto &entry) {
        return !entry->deferredGroup && !entry->referencedOutput && entry->encoding.kind == RenderContentKind::Color;
    });
}

/// Quad triangle indices: each quad [a, b, c, d] as [a, b, c, c, d, a].
std::shared_ptr<CornerMaskIndices> quadIndices(size_t vertexCount) {
    auto result = std::make_shared<CornerMaskIndices>();
    for (uint16_t base = 0; base < vertexCount; base += 4) {
        result->indices.insert(
            result->indices.end(),
            {base, (uint16_t)(base + 1), (uint16_t)(base + 2), (uint16_t)(base + 2), (uint16_t)(base + 3), base}
        );
    }
    return result;
}

/// The corner mask's draw parameters: the projection of a `width` x `height` destination and
/// finish's image parameters.
void setDrawParameters(CornerMaskDraw &draw, const MaskCorners &masks, double width, double height) {
    draw.projection = {2.0f / (float)width, -2.0f / (float)height, -1, 1};
    draw.blend = {masks.blend.x, masks.blend.y};
    draw.continuous = masks.continuous;
    draw.clampsCoordinates = masks.clampsCoordinates;
}

DrawListRequest childList(const DrawListRequest &list, const ContentList &children, ContentList *keptPassReleases) {
    DrawListRequest request;
    request.contents = &children;
    request.target = list.target;
    request.capture = list.capture;
    request.translation = list.translation;
    request.capturesPreviousContents = list.capturesPreviousContents;
    request.loadsTarget = true;
    request.keptPassReleases = keptPassReleases;
    return request;
}

/// Whether `rect` (in list points) lies strictly inside `clip`'s rounded boundary with at least
/// `margin` clip points of clearance on every side and corner so `roundedClipCoverage` evaluates
/// to 1.0 across `rect` and its 2x2 derivative neighborhood.
bool rectStrictlyInsideRoundedClip(const RoundedClip &clip, const Rect &rect, double renderScale) {
    if (clip.projectedToLocal || clip.projectedCorners || !(renderScale > 0) || !(clip.scale.width > 0) ||
        !(clip.scale.height > 0)) {
        return false;
    }
    const Rect bounds = standardized(rect);
    const double x0 = bounds.origin.x;
    const double y0 = bounds.origin.y;
    const double x1 = bounds.origin.x + bounds.size.width;
    const double y1 = bounds.origin.y + bounds.size.height;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) {
        return false;
    }
    const double margin = 2.0 * std::max(clip.scale.width, clip.scale.height) / renderScale;
    const auto radii = clip.radii.values();
    const bool continuous = clip.curve == CornerCurve::Continuous;
    const bool uneven =
        radii[0] != radii[1] || radii[0] != radii[2] || radii[0] != radii[3];

    const auto cornerDistance = [&](double qx, double qy) -> double {
        if (continuous && uneven) {
            static constexpr std::array<std::array<double, 2>, 4> kSigns = {
                std::array<double, 2>{-1.0, -1.0},
                std::array<double, 2>{-1.0, 1.0},
                std::array<double, 2>{1.0, 1.0},
                std::array<double, 2>{1.0, -1.0},
            };
            double maxDistance = std::max(std::fabs(qx) - clip.halfSize.width, std::fabs(qy) - clip.halfSize.height);
            for (size_t corner = 0; corner < 4; ++corner) {
                const double r = radii[corner];
                if (!(r > 0)) {
                    continue;
                }
                const double expandedRadius = kContinuousCornerExpansion * r;
                const double ux = std::max((kSigns[corner][0] * qx - clip.halfSize.width + expandedRadius) / expandedRadius, 0.0);
                const double uy = std::max((kSigns[corner][1] * qy - clip.halfSize.height + expandedRadius) / expandedRadius, 0.0);
                if (ux <= 0.0 || uy <= 0.0) {
                    continue;
                }
                const double len = std::hypot(ux, uy);
                const double maximum = std::max(ux, uy);
                const double tau = std::clamp(std::min(ux, uy) / maximum, 0.0, 1.0);
                const double poly = continuousCornerPolynomial(tau);
                const double cont = (len + 1.0) - 1.0 / (1.0 - tau * tau * poly);
                const double ex = std::max(kContinuousCornerExpansion * ux - kContinuousCornerInset, 0.0);
                const double ey = std::max(kContinuousCornerExpansion * uy - kContinuousCornerInset, 0.0);
                const double circ =
                    kContinuousCornerInverseExpansion * std::hypot(ex, ey) + kContinuousCornerCircularOffset;
                const double weight = uy > ux ? clip.blend[corner].x : clip.blend[corner].y;
                const double field = (cont + (circ - cont) * weight - 1.0) * expandedRadius;
                maxDistance = std::max(maxDistance, field);
            }
            return maxDistance;
        }
        const size_t corner = qx > 0.0 ? (qy > 0.0 ? 2 : 3) : (qy > 0.0 ? 1 : 0);
        const double r = radii[corner];
        const bool isContinuous =
            continuous && r > 0.0 && !(clip.blend[corner].x >= 1.0 && clip.blend[corner].y >= 1.0);
        if (isContinuous) {
            const double expandedRadius = kContinuousCornerExpansion * r;
            const double dx = std::fabs(qx) - clip.halfSize.width + expandedRadius;
            const double dy = std::fabs(qy) - clip.halfSize.height + expandedRadius;
            if (std::min(dx, dy) <= 0.0) {
                return std::max(dx, dy) - expandedRadius;
            }
            const double ux = dx / expandedRadius;
            const double uy = dy / expandedRadius;
            const double t = std::min(ux, uy) / std::max(ux, uy);
            const double poly = continuousCornerPolynomial(t);
            double value = std::hypot(ux, uy) - 1.0 / (1.0 - t * t * poly);
            const double weight = uy > ux ? clip.blend[corner].x : clip.blend[corner].y;
            if (weight > 0.0) {
                const double cx = std::max(kContinuousCornerExpansion * ux - kContinuousCornerInset, 0.0);
                const double cy = std::max(kContinuousCornerExpansion * uy - kContinuousCornerInset, 0.0);
                const double circ =
                    std::hypot(cx, cy) * kContinuousCornerInverseExpansion - kContinuousCornerInverseExpansion;
                value = value + (circ - value) * weight;
            }
            return expandedRadius * value;
        }
        const double wx = std::fabs(qx) - (clip.halfSize.width - r);
        const double wy = std::fabs(qy) - (clip.halfSize.height - r);
        const double g = std::max(wx, wy);
        return g > 0.0 ? std::hypot(std::max(wx, 0.0), std::max(wy, 0.0)) - r : g - r;
    };

    const std::array<Point, 4> corners = {Point{x0, y0}, Point{x1, y0}, Point{x1, y1}, Point{x0, y1}};
    for (const Point &point : corners) {
        const double qx = (point.x - clip.center.x) * clip.scale.width;
        const double qy = (point.y - clip.center.y) * clip.scale.height;
        if (std::fabs(qx) > clip.halfSize.width - margin || std::fabs(qy) > clip.halfSize.height - margin) {
            return false;
        }
        if (cornerDistance(qx, qy) > -margin) {
            return false;
        }
    }
    return true;
}

} // namespace

ContentList FrameBuilder::clipEntriesToRoundedBounds(
    size_t node,
    ContentList contents,
    size_t backgroundBegin,
    size_t backgroundEnd,
    const RenderContext &context,
    bool programmableBlending
) {
    const std::shared_ptr<Layer> &layer = scene_.layers()[node];
    const auto clip = roundedClipOfLayer(*layer, context.mapping);
    if (!clip) {
        return contents;
    }
    // The background's own clip, when it is the container's.
    std::vector<std::optional<size_t>> ownClips(contents.size());
    for (size_t index = backgroundBegin; index < backgroundEnd && index < contents.size(); ++index) {
        const auto &entry = *contents[index];
        for (size_t clipIndex = 0; clipIndex < entry.roundedClips.size(); ++clipIndex) {
            if (sameRoundedClip(entry.roundedClips[clipIndex], entry.frame.origin, *clip, {0, 0})) {
                ownClips[index] = clipIndex;
            }
        }
    }
    const auto draws = [](const RenderContent &entry) {
        return entry.compositesInParent && entry.encoding.kind == RenderContentKind::Color;
    };
    const bool masksAfterContents = scene_.appliesRoundedClipAfterContents(context.instance);
    const double renderScale = context.renderScale;
    const auto cornerInput = maskCornersInputOfLayer(*layer, context.mapping);
    // The corners in the list's pixels, with no destination clip: the draw clips them again.
    const auto corners = cornerInput
        ? MaskCorners::begin(maskCornersInputInPixels(*cornerInput, {0, 0}, renderScale, {0, 0}, cornerInput->destinationClip))
        : std::nullopt;
    uint8_t maskedCorners = 0;
    std::vector<Rect> regions;
    for (size_t corner = 0; corners && corner < 4; ++corner) {
        const auto &mask = corners->corners[corner];
        if (mask.skipped) {
            continue;
        }
        // The restore quad, in the list's points: the children's rounded clip covers everything there,
        // and finish restores the outer triangle at the corner image's coverage.
        double minX = INFINITY;
        double minY = INFINITY;
        double maxX = -INFINITY;
        double maxY = -INFINITY;
        for (size_t vertex = 0; vertex < 4; ++vertex) {
            const auto point = corners->base[vertex];
            minX = std::min<double>(minX, point.x + mask.origin.x);
            minY = std::min<double>(minY, point.y + mask.origin.y);
            maxX = std::max<double>(maxX, point.x + mask.origin.x);
            maxY = std::max<double>(maxY, point.y + mask.origin.y);
        }
        const Rect quad{minX / renderScale, minY / renderScale, (maxX - minX) / renderScale, (maxY - minY) / renderScale};
        if (!masksAfterContents) {
            // An entry that draws its children in place (a container that masks its own corners, a
            // backdrop group's surface) reaches the corner through each of them, as Core counts the
            // entries when it admits the container (`SceneSnapshot::readerReachesMaskedCorner`).
            const std::function<size_t(const RenderContent &)> reachingEntries = [&](const RenderContent &entry) -> size_t {
                if (!draws(entry)) {
                    return 0;
                }
                if (const auto &group = entry.deferredGroup; group && group->drawsChildrenInPlace()) {
                    size_t count = 0;
                    for (const auto &child : group->children) {
                        count += reachingEntries(*child);
                    }
                    return count;
                }
                return overlaps(entry.frame, quad) ? 1 : 0;
            };
            size_t reaching = 0;
            for (const auto &entry : contents) {
                reaching += reachingEntries(*entry);
            }
            if (reaching < 2) {
                continue;
            }
        }
        maskedCorners |= 1 << corner;
        regions.push_back(quad);
    }
    // `own` maps the background's own clip, centered in target points. `keepsOwnShape`: the background
    // keeps its own rounded shape and takes the mapped clip as well.
    const auto clipped = [&](
                             const RoundedClip &entryClip,
                             const std::function<RoundedClip(const RoundedClip &)> &own,
                             bool keepsOwnShape = false
                         ) {
        ContentList entries;
        entries.reserve(contents.size());
        for (size_t index = 0; index < contents.size(); ++index) {
            if (!ownClips[index]) {
                entries.push_back(entryWithRoundedClip(contents[index], entryClip));
                continue;
            }
            auto entry = std::make_shared<RenderContent>(*contents[index]);
            auto &ownClip = entry->roundedClips[*ownClips[index]];
            auto centered = ownClip;
            centered.center = {ownClip.center.x + entry->frame.origin.x, ownClip.center.y + entry->frame.origin.y};
            centered = own(centered);
            centered.center = ownClip.center;
            if (keepsOwnShape) {
                entry->roundedClips.push_back(centered);
            } else {
                ownClip = centered;
            }
            entries.push_back(entry);
        }
        return entries;
    };
    // Between a corner-mask bracket's save and restore the children are clipped to the rectangular raster
    // bounds.
    const auto childClip = [&](const auto &original) {
        return masksAfterContents ? rasterRoundedClipBounds(original, renderScale) : original;
    };
    const bool ownShapes = scene_.drawsOwnRoundedShapes(context.instance);
    if (ownShapes) {
        maskedCorners = 0;
    }
    bool directRoundedClip = false;
    if (!programmableBlending && maskedCorners != 0 && layer->compositingMode() == CompositingMode::SourceOver) {
        bool allPlainSourceOver = true;
        for (const auto &entry : contents) {
            if (!entry) {
                continue;
            }
            if (entry->state == RenderState::Failed) {
                allPlainSourceOver = false;
                break;
            }
            if (!entry->compositesInParent || !(entry->opacity > 0)) {
                continue;
            }
            if (entry->deferredGroup || entry->referencedOutput || entry->maskDraw ||
                entry->transparentSourceClip.has_value() || entry->encoding.kind != RenderContentKind::Color ||
                entry->compositingMode != CompositingMode::SourceOver) {
                allPlainSourceOver = false;
                break;
            }
        }
        if (allPlainSourceOver) {
            const double pad = 1.0 / renderScale;
            bool allCornersSingleBoundary = true;
            for (const Rect &region : regions) {
                const Rect expanded{
                    region.origin.x - pad,
                    region.origin.y - pad,
                    region.size.width + 2.0 * pad,
                    region.size.height + 2.0 * pad,
                };
                size_t boundaryCrossings = 0;
                for (const auto &entry : contents) {
                    if (!entry || !entry->compositesInParent || !(entry->opacity > 0)) {
                        continue;
                    }
                    if (!overlaps(entry->frame, expanded)) {
                        continue;
                    }
                    if (!entry->projectedCorners && rectStrictlyInsideRoundedClip(*clip, entry->frame, renderScale)) {
                        continue;
                    }
                    if (++boundaryCrossings > 1) {
                        allCornersSingleBoundary = false;
                        break;
                    }
                }
                if (!allCornersSingleBoundary) {
                    break;
                }
            }
            if (allCornersSingleBoundary) {
                maskedCorners = 0;
                directRoundedClip = true;
            }
        }
    }
    if (maskedCorners == 0) {
        // Nothing to restore: a corner-mask bracket whose corners begin skips, or IPR's own admission
        // clipping each entry. Without begin's geometry (a degenerate transform), with parts that
        // carry the rounded shape, or when a non-programmable-blending container has at most one
        // plain SourceOver entry crossing each corner's curved edge, each entry takes the rounded clip.
        if (directRoundedClip) {
            ContentList entries;
            entries.reserve(contents.size());
            for (size_t index = 0; index < contents.size(); ++index) {
                const auto &entry = contents[index];
                if (ownClips[index] || !entry ||
                    (!entry->projectedCorners && rectStrictlyInsideRoundedClip(*clip, entry->frame, renderScale))) {
                    entries.push_back(entry);
                } else {
                    entries.push_back(entryWithRoundedClip(entry, *clip));
                }
            }
            return entries;
        }
        if (!corners || ownShapes) {
            return clipped(*clip, [](const auto &own) {
                return own;
            });
        }
        return clipped(childClip(*clip), childClip);
    }
    auto group = std::make_shared<DeferredGroup>();
    group->layer = layer;
    group->masksCorners = true;
    group->cornerClip = *clip;
    group->cornerMask = cornerInput;
    group->maskedCorners = maskedCorners;
    if (masksAfterContents) {
        group->children = clipped(childClip(*clip), childClip, layer->hasExplicitCornerRadii());
    } else {
        group->cornerRegions = regions;
        group->children = clipped(withMaskRegions(*clip, regions), [&](const auto &own) {
            return withMaskRegions(own, regions);
        });
    }
    group->roundedChildren = clipped(*clip, [](const auto &own) {
        return own;
    });
    group->context = context;
    group->clipRect = projectionBoundsForRect(infiniteRect());
    group->opacity = 1;
    Rect drawn = nullRect();
    for (const auto &child : group->children) {
        drawn = unionRects(drawn, child->frame);
    }
    group->rasterRect = isNullRect(drawn) ? Rect{0, 0, 0, 0} : drawn;
    auto entry = std::make_shared<RenderContent>();
    entry->layer = layer;
    entry->frame = group->rasterRect;
    entry->opacity = 1;
    entry->encoding = colorEncoding();
    entry->state = RenderState::Ready;
    entry->deferredGroup = group;
    // Only a mask drawn into the frame's own target copies the drawable; one inside a raster or a
    // backdrop group's capture surface copies that.
    cornerMasksReadFrameTarget_ |= drawsIntoFrameTarget(context.instance);
    return {entry};
}

void FrameBuilder::drawCornerMaskedGroup(
    const std::shared_ptr<RenderContent> &content,
    const DrawListRequest &list,
    DrawListBackend &backend,
    ContentList &consumed
) {
    const auto &group = content->deferredGroup;
    const std::shared_ptr<Layer> layer = group->layer.lock();
    const RenderContext &context = backend.context();
    FrameMetrics *metrics = context.frameMetrics.get();
    const double renderScale = context.renderScale;
    const AttributionScope attribution(recorder_, RenderPassReason::cornerMask, layer.get());
    const SurfaceRef &target = list.target;
    const CaptureTarget *capture = list.capture;
    const auto &description = target->description();
    const double targetWidth = (double)description.allocatedWidth;
    const double targetHeight = (double)description.allocatedHeight;
    const bool drawsGroupSurface = capture && capture->groupSurface && capture->surface &&
        capture->surface->backendObject() == target->backendObject();
    const Point surfaceOrigin = drawsGroupSurface ? capture->texelOrigin() : Point{0, 0};
    const auto drawRoundedChildren = [&] {
        if (metrics) {
            metrics->cornerMaskFallbacks += 1;
        }
        drawList(childList(list, group->roundedChildren, nullptr), backend);
    };
    const bool programmable = backend.supportsProgrammableBlending();
    const double extentX = drawsGroupSurface
        ? std::min<double>(targetWidth, capture->surfaceRect.maxX - capture->surfaceRect.minX)
        : targetWidth;
    const double extentY = drawsGroupSurface
        ? std::min<double>(targetHeight, capture->surfaceRect.maxY - capture->surfaceRect.minY)
        : targetHeight;
    const Rect destinationClip{surfaceOrigin.x, surfaceOrigin.y, extentX, extentY};
    // The attachment alias reads the destination in the pass; the packed copy samples it.
    const bool aliases = programmable && backend.supportsCornerMaskAttachment() && drawsWithinThePass(group->children);
    std::optional<MaskCorners> masks;
    if (group->cornerMask && (aliases || backend.isTargetSampleable())) {
        masks = MaskCorners::begin(maskCornersInputInPixels(*group->cornerMask, list.translation, renderScale, {0, 0}, destinationClip));
    }
    if (!masks) {
        drawRoundedChildren();
        return;
    }
    for (size_t corner = 0; corner < 4; ++corner) {
        if ((group->maskedCorners & (1 << corner)) == 0) {
            masks->corners[corner].skipped = true;
        }
    }
    if (masks->empty()) {
        drawList(childList(list, group->children, nullptr), backend);
        return;
    }
    const double drawWidth = drawsGroupSurface ? capture->pixelSize.width : targetWidth;
    const double drawHeight = drawsGroupSurface ? capture->pixelSize.height : targetHeight;
    if (aliases) {
        if (backend.hasAliasedCornerMaskPipelines()) {
            drawAliasedCornerMask(*masks, *group, list, backend, consumed, destinationClip, {drawWidth, drawHeight});
            return;
        }
        if (!backend.isTargetSampleable()) {
            drawRoundedChildren();
            return;
        }
    }
    const auto restore = programmable ? CornerMaskRestore::texture : CornerMaskRestore::twoDraw;
    if (!backend.hasPackedCornerMaskPipelines(restore)) {
        drawRoundedChildren();
        return;
    }
    // Each active capture with its one-pixel border, at its fixed position in the packed surface,
    // limited to the destination clip, read from the target's texels.
    std::vector<CornerMaskSave> saves;
    uint64_t savedPixels = 0;
    for (const auto &corner : masks->corners) {
        if (corner.skipped) {
            continue;
        }
        const double sourceMinX = std::max(destinationClip.origin.x, corner.capture.origin.x - 1);
        const double sourceMinY = std::max(destinationClip.origin.y, corner.capture.origin.y - 1);
        const double sourceMaxX = std::min(destinationClip.origin.x + extentX, corner.capture.origin.x + corner.capture.size.width + 1);
        const double sourceMaxY = std::min(destinationClip.origin.y + extentY, corner.capture.origin.y + corner.capture.size.height + 1);
        if (!(sourceMaxX > sourceMinX) || !(sourceMaxY > sourceMinY)) {
            continue;
        }
        const double atlasX = corner.atlasOrigin.x + (sourceMinX - (corner.capture.origin.x - 1));
        const double atlasY = corner.atlasOrigin.y + (sourceMinY - (corner.capture.origin.y - 1));
        CornerMaskSave save;
        save.atlas = {(uint32_t)(size_t)atlasX, (uint32_t)(size_t)atlasY, (uint32_t)(size_t)(sourceMaxX - sourceMinX),
            (uint32_t)(size_t)(sourceMaxY - sourceMinY)};
        save.offset = {(int32_t)(atlasX - (sourceMinX - surfaceOrigin.x)), (int32_t)(atlasY - (sourceMinY - surfaceOrigin.y))};
        saves.push_back(save);
        savedPixels += (uint64_t)save.atlas[2] * save.atlas[3];
    }
    const SurfaceRef saved = backend.saveCornerRegions((size_t)masks->atlasSize.width, (size_t)masks->atlasSize.height, saves, savedPixels);
    if (!saved) {
        // begin's allocation failure leaves no saved surface; finish then has nothing to restore.
        drawRoundedChildren();
        return;
    }
    if (metrics) {
        metrics->cornerMasks += 1;
        metrics->cornerMaskRegions += saves.size();
        metrics->cornerMaskPixels += savedPixels;
    }

    // The children leave the destination's pass open for the restoration.
    drawList(childList(list, group->children, &consumed), backend);

    // The restoration is a further draw of the destination's open pass (the one the children left
    // open), or of a pass that loads it.
    if (!backend.openLoadingPass()) {
        // The pass is valid by construction (a sampleable render target, loaded and stored), so this
        // fails only when the command stream can no longer encode: no later pass of the frame is
        // encoded either, and the frame is lost as a whole.
        backend.releaseSurface(saved);
        return;
    }
    // finish's quads, in the corners' order: the corner image's coordinates and the saved copy's
    // texels. The programmable branch replaces the inner vertex with its
    // successor; the two-draw branch draws the full quad.
    CornerMaskDraw draw;
    for (const auto &corner : masks->corners) {
        if (corner.skipped) {
            continue;
        }
        const float savedX = static_cast<float>(corner.atlasOrigin.x + 1 - corner.capture.origin.x);
        const float savedY = static_cast<float>(corner.atlasOrigin.y + 1 - corner.capture.origin.y);
        // A group surface's pass is placed in the destination's pixel space (its viewport starts at
        // minus the surface origin): the positions are the destination's pixels.
        std::array<CornerMaskVertex, 4> quad;
        for (size_t vertex = 0; vertex < 4; ++vertex) {
            const auto point = corner.vertices[vertex];
            const auto image = corner.circleTexcoords[vertex];
            quad[vertex] = {{point.x, point.y}, {image.x, image.y}, {point.x + savedX, point.y + savedY}};
        }
        if (programmable) {
            quad[corner.innerVertex] = quad[(corner.innerVertex + 1) % 4];
        }
        draw.vertices.insert(draw.vertices.end(), quad.begin(), quad.end());
    }
    auto indices = quadIndices(draw.vertices.size());
    if (!backend.encodeCornerMaskIndices(*indices)) {
        backend.releaseSurface(saved);
        return;
    }
    draw.indices = indices;
    setDrawParameters(draw, *masks, drawWidth, drawHeight);
    draw.restore = restore;
    draw.scissor = {0, 0, (uint32_t)(size_t)extentX, (uint32_t)(size_t)extentY};
    draw.restoredScissor = {0, 0, (uint32_t)description.allocatedWidth, (uint32_t)description.allocatedHeight};
    draw.quadCount = (uint32_t)(indices->indices.size() / 6);
    draw.pixels = savedPixels;
    backend.drawCornerMaskRestore(draw, saved);
    backend.releaseSurface(saved);
}

std::optional<FrameBuilder::PreparedCornerMaskGroup> FrameBuilder::prepareBatchableCornerMaskGroup(
    const DeferredGroup &group,
    const DrawListRequest &list,
    DrawListBackend &backend
) {
    const std::shared_ptr<Layer> layer = group.layer.lock();
    if (!layer || !group.masksCorners || !group.cornerMask) {
        return std::nullopt;
    }
    const RenderContext &context = backend.context();
    const double renderScale = context.renderScale;
    const SurfaceRef &target = list.target;
    const CaptureTarget *capture = list.capture;
    const auto &description = target->description();
    const double targetWidth = (double)description.allocatedWidth;
    const double targetHeight = (double)description.allocatedHeight;
    const bool drawsGroupSurface = capture && capture->groupSurface && capture->surface &&
        capture->surface->backendObject() == target->backendObject();
    const Point surfaceOrigin = drawsGroupSurface ? capture->texelOrigin() : Point{0, 0};
    const bool programmable = backend.supportsProgrammableBlending();
    const double extentX = drawsGroupSurface
        ? std::min<double>(targetWidth, capture->surfaceRect.maxX - capture->surfaceRect.minX)
        : targetWidth;
    const double extentY = drawsGroupSurface
        ? std::min<double>(targetHeight, capture->surfaceRect.maxY - capture->surfaceRect.minY)
        : targetHeight;
    const Rect destinationClip{surfaceOrigin.x, surfaceOrigin.y, extentX, extentY};
    const bool aliases = programmable && backend.supportsCornerMaskAttachment() && drawsWithinThePass(group.children);
    if (aliases && backend.hasAliasedCornerMaskPipelines()) {
        return std::nullopt;
    }
    if (!backend.isTargetSampleable()) {
        return std::nullopt;
    }
    auto masks = MaskCorners::begin(
        maskCornersInputInPixels(*group.cornerMask, list.translation, renderScale, {0, 0}, destinationClip)
    );
    if (!masks) {
        return std::nullopt;
    }
    for (size_t corner = 0; corner < 4; ++corner) {
        if ((group.maskedCorners & (1 << corner)) == 0) {
            masks->corners[corner].skipped = true;
        }
    }
    if (masks->empty()) {
        return std::nullopt;
    }
    const auto restore = programmable ? CornerMaskRestore::texture : CornerMaskRestore::twoDraw;
    if (!backend.hasPackedCornerMaskPipelines(restore)) {
        return std::nullopt;
    }
    PreparedCornerMaskGroup prepared;
    prepared.layer = layer;
    prepared.group = &group;
    prepared.masks = *masks;
    PixelBounds bounds{};
    for (const auto &corner : masks->corners) {
        if (corner.skipped) {
            continue;
        }
        const double sourceMinX = std::max(destinationClip.origin.x, corner.capture.origin.x - 1);
        const double sourceMinY = std::max(destinationClip.origin.y, corner.capture.origin.y - 1);
        const double sourceMaxX = std::min(destinationClip.origin.x + extentX, corner.capture.origin.x + corner.capture.size.width + 1);
        const double sourceMaxY = std::min(destinationClip.origin.y + extentY, corner.capture.origin.y + corner.capture.size.height + 1);
        if (!(sourceMaxX > sourceMinX) || !(sourceMaxY > sourceMinY)) {
            continue;
        }
        const double atlasX = corner.atlasOrigin.x + (sourceMinX - (corner.capture.origin.x - 1));
        const double atlasY = corner.atlasOrigin.y + (sourceMinY - (corner.capture.origin.y - 1));
        CornerMaskSave save;
        save.atlas = {(uint32_t)(size_t)atlasX, (uint32_t)(size_t)atlasY, (uint32_t)(size_t)(sourceMaxX - sourceMinX),
            (uint32_t)(size_t)(sourceMaxY - sourceMinY)};
        save.offset = {(int32_t)(atlasX - (sourceMinX - surfaceOrigin.x)), (int32_t)(atlasY - (sourceMinY - surfaceOrigin.y))};
        prepared.saves.push_back(save);
        prepared.savedPixels += (uint64_t)save.atlas[2] * save.atlas[3];

        double quadMinX = sourceMinX;
        double quadMinY = sourceMinY;
        double quadMaxX = sourceMaxX;
        double quadMaxY = sourceMaxY;
        const float savedX = static_cast<float>(corner.atlasOrigin.x + 1 - corner.capture.origin.x);
        const float savedY = static_cast<float>(corner.atlasOrigin.y + 1 - corner.capture.origin.y);
        std::array<CornerMaskVertex, 4> quad;
        for (size_t vertex = 0; vertex < 4; ++vertex) {
            const auto point = corner.vertices[vertex];
            const auto image = corner.circleTexcoords[vertex];
            quad[vertex] = {{point.x, point.y}, {image.x, image.y}, {point.x + savedX, point.y + savedY}};
            quadMinX = std::min<double>(quadMinX, point.x);
            quadMinY = std::min<double>(quadMinY, point.y);
            quadMaxX = std::max<double>(quadMaxX, point.x);
            quadMaxY = std::max<double>(quadMaxY, point.y);
        }
        if (programmable) {
            quad[corner.innerVertex] = quad[(corner.innerVertex + 1) % 4];
        }
        prepared.restoreDraw.vertices.insert(prepared.restoreDraw.vertices.end(), quad.begin(), quad.end());
        const int32_t x0 = static_cast<int32_t>(std::floor(quadMinX - surfaceOrigin.x));
        const int32_t y0 = static_cast<int32_t>(std::floor(quadMinY - surfaceOrigin.y));
        const int32_t x1 = static_cast<int32_t>(std::ceil(quadMaxX - surfaceOrigin.x));
        const int32_t y1 = static_cast<int32_t>(std::ceil(quadMaxY - surfaceOrigin.y));
        if (x1 > x0 && y1 > y0) {
            bounds = unitedPixelBounds(bounds, PixelBounds{x0, y0, x1 - x0, y1 - y0});
        }
    }
    if (prepared.saves.empty() || prepared.restoreDraw.vertices.empty() || isEmptyPixelBounds(bounds)) {
        return std::nullopt;
    }
    const double drawWidth = drawsGroupSurface ? capture->pixelSize.width : targetWidth;
    const double drawHeight = drawsGroupSurface ? capture->pixelSize.height : targetHeight;
    prepared.restoreDraw.indices = quadIndices(prepared.restoreDraw.vertices.size());
    setDrawParameters(prepared.restoreDraw, *masks, drawWidth, drawHeight);
    prepared.restoreDraw.restore = restore;
    prepared.restoreDraw.scissor = {0, 0, (uint32_t)(size_t)extentX, (uint32_t)(size_t)extentY};
    prepared.restoreDraw.restoredScissor = {0, 0, (uint32_t)description.allocatedWidth, (uint32_t)description.allocatedHeight};
    prepared.restoreDraw.quadCount = (uint32_t)(prepared.restoreDraw.indices->indices.size() / 6);
    prepared.restoreDraw.pixels = prepared.savedPixels;
    prepared.cornerBounds = bounds;
    return prepared;
}

void FrameBuilder::executeCornerMaskedBatch(
    std::vector<PreparedCornerMaskGroup> &batch,
    const DrawListRequest &list,
    DrawListBackend &backend,
    ContentList &consumed
) {
    FrameMetrics *metrics = backend.context().frameMetrics.get();
    ContentList mergedChildren;
    size_t totalChildren = 0;
    for (const auto &item : batch) {
        totalChildren += item.group->children.size();
    }
    mergedChildren.reserve(totalChildren);

    // Shelf-pack the batch's saved corner regions into shared pooled atlas surfaces so disjoint
    // rounded containers share one save pass and merged restore draws.
    struct AtlasChunk {
        SurfaceRef saved;
        std::vector<size_t> itemIndices;
        std::vector<std::array<uint32_t, 2>> itemOffsets;
        size_t width = 0;
        size_t height = 0;
        std::vector<CornerMaskSave> saves;
        uint64_t savedPixels = 0;
    };
    const size_t atlasLimit = std::min<size_t>(std::max<size_t>(static_cast<size_t>(maximumTextureDimension_), 256), 2048);
    constexpr size_t kAtlasGutter = 1;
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
    for (size_t index = 0; index < batch.size(); ++index) {
        const size_t itemW = static_cast<size_t>(batch[index].masks.atlasSize.width);
        const size_t itemH = static_cast<size_t>(batch[index].masks.atlasSize.height);
        if (itemW == 0 || itemH == 0) {
            continue;
        }
        const bool needsNewRow = cursorX > 0 && cursorX + kAtlasGutter + itemW > atlasLimit;
        size_t placeX = needsNewRow ? 0 : (cursorX > 0 ? cursorX + kAtlasGutter : 0);
        size_t placeY = needsNewRow ? cursorY + shelfHeight + kAtlasGutter : cursorY;
        if (!current.itemIndices.empty() && (placeX + itemW > atlasLimit || placeY + itemH > atlasLimit)) {
            flushChunk();
            placeX = 0;
            placeY = 0;
        }
        current.itemIndices.push_back(index);
        current.itemOffsets.push_back({static_cast<uint32_t>(placeX), static_cast<uint32_t>(placeY)});
        current.width = std::max(current.width, placeX + itemW);
        current.height = std::max(current.height, placeY + itemH);
        for (CornerMaskSave save : batch[index].saves) {
            save.atlas[0] += static_cast<uint32_t>(placeX);
            save.atlas[1] += static_cast<uint32_t>(placeY);
            save.offset[0] += static_cast<int32_t>(placeX);
            save.offset[1] += static_cast<int32_t>(placeY);
            current.saves.push_back(save);
        }
        current.savedPixels += batch[index].savedPixels;
        cursorX = placeX + itemW;
        cursorY = placeY;
        shelfHeight = needsNewRow ? itemH : std::max(shelfHeight, itemH);
    }
    flushChunk();

    bool anySaved = false;
    std::vector<bool> itemSaved(batch.size(), false);
    const auto bucketWidth = [atlasLimit](size_t extent) -> size_t {
        if (extent <= 256) {
            return extent;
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
            return extent;
        }
        return std::min<size_t>((extent + 127) & ~size_t{127}, atlasLimit);
    };
    for (auto &chunk : chunks) {
        const auto &firstItem = batch[chunk.itemIndices.front()];
        const AttributionScope attribution(recorder_, RenderPassReason::cornerMask, firstItem.layer.get());
        chunk.saved = backend.saveCornerRegions(
            bucketWidth(chunk.width), bucketHeight(chunk.height), chunk.saves, chunk.savedPixels
        );
        if (chunk.saved) {
            anySaved = true;
            for (size_t slot = 0; slot < chunk.itemIndices.size(); ++slot) {
                const size_t itemIndex = chunk.itemIndices[slot];
                auto &item = batch[itemIndex];
                const float ox = static_cast<float>(chunk.itemOffsets[slot][0]);
                const float oy = static_cast<float>(chunk.itemOffsets[slot][1]);
                if (ox != 0.0f || oy != 0.0f) {
                    for (auto &vertex : item.restoreDraw.vertices) {
                        vertex.savedCoordinate[0] += ox;
                        vertex.savedCoordinate[1] += oy;
                    }
                }
                itemSaved[itemIndex] = true;
                if (metrics) {
                    metrics->cornerMasks += 1;
                    metrics->cornerMaskRegions += item.saves.size();
                    metrics->cornerMaskPixels += item.savedPixels;
                }
            }
            continue;
        }
        // Fall back to individual saves if a shared atlas surface could not be acquired.
        for (const size_t itemIndex : chunk.itemIndices) {
            auto &item = batch[itemIndex];
            const AttributionScope itemAttribution(recorder_, RenderPassReason::cornerMask, item.layer.get());
            item.saved = backend.saveCornerRegions(
                static_cast<size_t>(item.masks.atlasSize.width),
                static_cast<size_t>(item.masks.atlasSize.height),
                item.saves,
                item.savedPixels
            );
            if (item.saved) {
                anySaved = true;
                itemSaved[itemIndex] = true;
                if (metrics) {
                    metrics->cornerMasks += 1;
                    metrics->cornerMaskRegions += item.saves.size();
                    metrics->cornerMaskPixels += item.savedPixels;
                }
            } else if (metrics) {
                metrics->cornerMaskFallbacks += 1;
            }
        }
    }
    for (size_t index = 0; index < batch.size(); ++index) {
        const auto &item = batch[index];
        if (itemSaved[index]) {
            mergedChildren.insert(mergedChildren.end(), item.group->children.begin(), item.group->children.end());
        } else {
            mergedChildren.insert(
                mergedChildren.end(), item.group->roundedChildren.begin(), item.group->roundedChildren.end()
            );
        }
    }
    const auto releaseAllSaved = [&]() {
        for (auto &chunk : chunks) {
            if (chunk.saved) {
                backend.releaseSurface(chunk.saved);
                chunk.saved = nullptr;
            }
        }
        for (auto &item : batch) {
            if (item.saved) {
                backend.releaseSurface(item.saved);
                item.saved = nullptr;
            }
        }
    };
    if (!anySaved) {
        drawList(childList(list, mergedChildren, nullptr), backend);
        return;
    }
    drawList(childList(list, mergedChildren, &consumed), backend);
    if (!backend.openLoadingPass()) {
        releaseAllSaved();
        return;
    }
    // Keep merged restore vertex buffers within Metal's 4 KiB inline `setVertexBytes` limit
    // (128 vertices * 24 bytes = 3072 bytes).
    constexpr size_t kMaxMergedRestoreVertices = 128;
    const auto compatibleRestore = [](const CornerMaskDraw &a, const CornerMaskDraw &b) {
        return a.restore == b.restore && a.continuous == b.continuous &&
               a.clampsCoordinates == b.clampsCoordinates && a.blend == b.blend &&
               a.projection == b.projection && a.scissor == b.scissor && a.restoredScissor == b.restoredScissor;
    };
    for (auto &chunk : chunks) {
        if (!chunk.saved) {
            for (const size_t itemIndex : chunk.itemIndices) {
                auto &item = batch[itemIndex];
                if (!item.saved) {
                    continue;
                }
                const AttributionScope attribution(recorder_, RenderPassReason::cornerMask, item.layer.get());
                if (backend.encodeCornerMaskIndices(*item.restoreDraw.indices)) {
                    backend.drawCornerMaskRestore(item.restoreDraw, item.saved);
                }
                backend.releaseSurface(item.saved);
                item.saved = nullptr;
            }
            continue;
        }
        // Merge items in this shared atlas that share identical restore parameters into single draws.
        std::vector<bool> emitted(chunk.itemIndices.size(), false);
        for (size_t start = 0; start < chunk.itemIndices.size(); ++start) {
            if (emitted[start]) {
                continue;
            }
            const auto &seed = batch[chunk.itemIndices[start]];
            CornerMaskDraw merged = seed.restoreDraw;
            emitted[start] = true;
            bool combined = false;
            for (size_t next = start + 1; next < chunk.itemIndices.size(); ++next) {
                if (emitted[next]) {
                    continue;
                }
                const auto &other = batch[chunk.itemIndices[next]].restoreDraw;
                if (!compatibleRestore(merged, other)) {
                    continue;
                }
                if (merged.vertices.size() + other.vertices.size() > kMaxMergedRestoreVertices) {
                    break;
                }
                merged.vertices.insert(merged.vertices.end(), other.vertices.begin(), other.vertices.end());
                merged.pixels += other.pixels;
                emitted[next] = true;
                combined = true;
            }
            if (combined) {
                merged.indices = quadIndices(merged.vertices.size());
                merged.quadCount = static_cast<uint32_t>(merged.indices->indices.size() / 6);
            }
            const AttributionScope attribution(recorder_, RenderPassReason::cornerMask, seed.layer.get());
            if (backend.encodeCornerMaskIndices(*merged.indices)) {
                backend.drawCornerMaskRestore(merged, chunk.saved);
            }
        }
        backend.releaseSurface(chunk.saved);
        chunk.saved = nullptr;
    }
}

// MaskCorners with its saved copy aliased to the pass's auxiliary attachment: the copy writes each active capture's pixels of the destination into
// the attachment, the children draw in the same pass, and finish reads the attachment where the packed
// path samples its surface.
void FrameBuilder::drawAliasedCornerMask(
    const MaskCorners &masks,
    const DeferredGroup &group,
    const DrawListRequest &list,
    DrawListBackend &backend,
    ContentList &consumed,
    const Rect &destinationClip,
    std::array<double, 2> targetSize
) {
    FrameMetrics *metrics = backend.context().frameMetrics.get();
    if (!backend.openLoadingPass()) {
        return;
    }
    const OpenPassIdentity pass = backend.openPass();
    // The captures and finish's quads, in the destination's pixels (a group surface's pass is placed
    // there).
    CornerMaskDraw captures;
    CornerMaskDraw restores;
    uint64_t capturedPixels = 0;
    for (const auto &corner : masks.corners) {
        if (corner.skipped) {
            continue;
        }
        // The capture with its one-pixel border, as the packed copy takes it: a quad whose origin and
        // size both have fractions reaches a pixel past the integer capture.
        const float minX = static_cast<float>(std::max(destinationClip.origin.x, corner.capture.origin.x - 1));
        const float minY = static_cast<float>(std::max(destinationClip.origin.y, corner.capture.origin.y - 1));
        const float maxX = static_cast<float>(
            std::min(destinationClip.origin.x + destinationClip.size.width, corner.capture.origin.x + corner.capture.size.width + 1)
        );
        const float maxY = static_cast<float>(
            std::min(destinationClip.origin.y + destinationClip.size.height, corner.capture.origin.y + corner.capture.size.height + 1)
        );
        if (!(maxX > minX) || !(maxY > minY)) {
            continue;
        }
        for (const auto point : {std::array<float, 2>{minX, minY}, std::array<float, 2>{maxX, minY},
                 std::array<float, 2>{maxX, maxY}, std::array<float, 2>{minX, maxY}}) {
            captures.vertices.push_back({point, {0, 0}, {0, 0}});
        }
        capturedPixels += (uint64_t)(maxX - minX) * (uint64_t)(maxY - minY);
        std::array<CornerMaskVertex, 4> quad;
        for (size_t vertex = 0; vertex < 4; ++vertex) {
            const auto point = corner.vertices[vertex];
            const auto image = corner.circleTexcoords[vertex];
            quad[vertex] = {{point.x, point.y}, {image.x, image.y}, {0, 0}};
        }
        quad[corner.innerVertex] = quad[(corner.innerVertex + 1) % 4];
        restores.vertices.insert(restores.vertices.end(), quad.begin(), quad.end());
    }
    if (captures.vertices.empty()) {
        drawList(childList(list, group.children, &consumed), backend);
        return;
    }
    auto indices = quadIndices(captures.vertices.size());
    if (!backend.encodeCornerMaskIndices(*indices)) {
        drawList(childList(list, group.roundedChildren, nullptr), backend);
        return;
    }
    const uint32_t quads = (uint32_t)(indices->indices.size() / 6);
    for (auto *draw : {&captures, &restores}) {
        draw->indices = indices;
        setDrawParameters(*draw, masks, targetSize[0], targetSize[1]);
        draw->restore = CornerMaskRestore::attachment;
        draw->quadCount = quads;
        draw->pixels = capturedPixels;
    }
    backend.drawCornerMaskCopy(captures);
    drawList(childList(list, group.children, &consumed), backend);
    if (!(backend.openPass() == pass)) {
        // The attachment holds the saved copy only within its pass.
        cornerMaskAliasGate_.report(DiagnosticLevel::Error, "CornerMask", "a corner mask's children ended the pass its saved copy aliases");
        return;
    }
    backend.drawCornerMaskRestore(restores, nullptr);
    if (metrics) {
        metrics->cornerMasks += 1;
        metrics->cornerMaskAliases += 1;
        metrics->cornerMaskRegions += indices->indices.size() / 6;
        metrics->cornerMaskPixels += capturedPixels;
    }
}

} // namespace ipr::rendering
