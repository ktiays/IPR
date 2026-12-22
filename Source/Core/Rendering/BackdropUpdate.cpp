//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/BackdropUpdate.h"
#include "Rendering/DamageRegion.h"
#include "Rendering/GlassDraw.h"
#include "Rendering/ProjectedClipGeometry.h"
#include "Rendering/RectGeometry.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorAddFilter.h"
#include "Scene/ColorBrightnessFilter.h"
#include "Scene/ChromaticAberrationFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/LuminanceColorMapFilter.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Scene/MultiplyColorFilter.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/VariableBlurFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include <algorithm>
#include <cmath>

namespace ipr::rendering {

namespace {

/// Coordinate clamp limits applied to a device box before taking its integer exterior.
constexpr double kMinCoordinate = -static_cast<double>((1u << 29) - 1u);
constexpr double kMaxCoordinate = static_cast<double>(1u << 29);
constexpr size_t kMaxBackdropRegionRects = 64;
constexpr int32_t kMaxFiniteExtent = (1 << 30) - 2;
constexpr float kUpdateRateSlackSeconds = 0.0005f;

bool hasArea(const PixelBounds &bounds) {
    return std::min(bounds.width, bounds.height) >= 1;
}

/// Clamp the device box to the supported range and round it outward. A zero or undefined side returns the zero rectangle.
PixelBounds exteriorBounds(const ProjectionBounds &box, bool *integral = nullptr) {
    if (integral) {
        *integral = true;
    }
    if (box.kind == ProjectionBoundsKind::Empty) {
        return {};
    }
    Rect rect =
        box.kind == ProjectionBoundsKind::Unbounded
            ? Rect{kMinCoordinate, kMinCoordinate, kMaxCoordinate - kMinCoordinate, kMaxCoordinate - kMinCoordinate}
            : box.rect;
    const double x = std::max(rect.origin.x, kMinCoordinate);
    const double y = std::max(rect.origin.y, kMinCoordinate);
    const double width = std::min(rect.size.width, kMaxCoordinate - x);
    const double height = std::min(rect.size.height, kMaxCoordinate - y);
    if (width == 0 || height == 0 || !std::isfinite(width) || !std::isfinite(height)) {
        return {};
    }
    const double minX = std::floor(x);
    const double minY = std::floor(y);
    const double maxX = std::ceil(std::min(x + width, kMaxCoordinate));
    const double maxY = std::ceil(std::min(y + height, kMaxCoordinate));
    PixelBounds result{(int32_t)minX, (int32_t)minY, (int32_t)(maxX - minX), (int32_t)(maxY - minY)};
    if (integral) {
        *integral = x == result.x && y == result.y && width == result.width && height == result.height;
    }
    return result;
}

/// Intersect with `other`. A miss leaves a zero-size rectangle.
PixelBounds intersected(PixelBounds bounds, const PixelBounds &other) {
    if (!hasArea(bounds)) {
        return bounds;
    }
    if (!hasArea(other)) {
        bounds.width = bounds.height = 0;
        return bounds;
    }
    const int32_t minX = std::max(bounds.x, other.x);
    const int32_t minY = std::max(bounds.y, other.y);
    const int32_t width = std::min(bounds.x + bounds.width, other.x + other.width) - minX;
    const int32_t height = std::min(bounds.y + bounds.height, other.y + other.height) - minY;
    if (width < 1 || height < 1) {
        bounds.width = bounds.height = 0;
        return bounds;
    }
    return {minX, minY, width, height};
}

/// The union of two rects' extents, as a record's damage bounds grow.
PixelBounds unitedBounds(const PixelBounds &a, const PixelBounds &b) {
    if (!hasArea(a)) {
        return b;
    }
    if (!hasArea(b)) {
        return a;
    }
    const int32_t minX = std::min(a.x, b.x);
    const int32_t minY = std::min(a.y, b.y);
    return {
        minX,
        minY,
        std::max(a.x + a.width, b.x + b.width) - minX,
        std::max(a.y + a.height, b.y + b.height) - minY
    };
}

/// Find the bounding rectangle of the region.
PixelBounds regionBounds(const BackdropRegion &region) {
    PixelBounds bounds;
    for (const auto &rect : region) {
        bounds = unitedBounds(bounds, rect);
    }
    return bounds;
}

/// Append the rectangle, collapsing the region to its bounding box when it exceeds `kMaxBackdropRegionRects`.
void unite(BackdropRegion &region, const PixelBounds &rect, bool collapses) {
    if (!hasArea(rect)) {
        return;
    }
    if (collapses) {
        if (std::any_of(region.begin(), region.end(), [&](const auto &held) {
                return containsPixelBounds(held, rect);
            })) {
            return;
        }
        std::erase_if(region, [&](const auto &held) { return containsPixelBounds(rect, held); });
    }
    region.push_back(rect);
    if (collapses && region.size() > kMaxBackdropRegionRects) {
        region = {regionBounds(region)};
    }
}

BackdropRegion intersectedRegion(const BackdropRegion &region, const PixelBounds &bounds) {
    BackdropRegion result;
    for (const auto &rect : region) {
        const auto clipped = intersected(rect, bounds);
        if (hasArea(clipped)) {
            result.push_back(clipped);
        }
    }
    return result;
}

/// The grow of a rect by `outset` pixels on each side, collapsing a side below one to a zero size.
PixelBounds outsetBounds(PixelBounds bounds, int32_t outset) {
    if (std::max(bounds.width, bounds.height) > kMaxFiniteExtent) {
        return bounds;
    }
    bounds.x -= outset;
    bounds.y -= outset;
    bounds.width += 2 * outset;
    bounds.height += 2 * outset;
    if (bounds.width < 1 || bounds.height < 1) {
        bounds.width = bounds.height = 0;
    }
    return bounds;
}

/// ⌈0.5 / scale⌉ for a group whose scale is not one, as invalidation and finalize outset a scaled
/// group's damage.
int32_t scaledDamageOutset(float scale) {
    return scale == 1 ? 0 : (int32_t)std::ceil(0.5f / scale);
}

Rect mappedRect(const Rect &rect, const ProjectionMatrix &from, const ProjectionMatrix &to) {
    const auto inverse = inverseClipProjection(to);
    if (!inverse) {
        return {};
    }
    const auto mapped = projectedBounds({ProjectionBoundsKind::Finite, rect}, multiply(*inverse, from));
    return mapped.kind == ProjectionBoundsKind::Finite ? mapped.rect : Rect{};
}

bool rectHasArea(const Rect &rect) {
    return rect.size.width > 0 && rect.size.height > 0;
}

} // namespace

bool filtersMerge(const Filter &a, const Filter &b) {
    if (typeid(a) != typeid(b)) {
        return false;
    }
    if (const auto *blur = dynamic_cast<const BlurFilter *>(&a)) {
        return blur->radius() == static_cast<const BlurFilter &>(b).radius();
    }
    if (const auto *matrix = dynamic_cast<const ColorMatrixFilter *>(&a)) {
        const ColorMatrix first = matrix->colorMatrix();
        const ColorMatrix second = static_cast<const ColorMatrixFilter &>(b).colorMatrix();
        const float *x = &first.m11;
        const float *y = &second.m11;
        for (size_t index = 0; index < 20; ++index) {
            if (x[index] != y[index]) {
                return false;
            }
        }
        return true;
    }
    if (const auto *brightness = dynamic_cast<const ColorBrightnessFilter *>(&a)) {
        return brightness->amount() == static_cast<const ColorBrightnessFilter &>(b).amount();
    }
    if (const auto *pair = dynamic_cast<const OpacityPairFilter *>(&a)) {
        return pair->amount() == static_cast<const OpacityPairFilter &>(b).amount();
    }
    if (const auto *curve = dynamic_cast<const LuminanceCurveMapFilter *>(&a)) {
        const auto &other = static_cast<const LuminanceCurveMapFilter &>(b);
        return curve->amount() == other.amount() && curve->values() == other.values();
    }
    if (const auto *aberration = dynamic_cast<const ChromaticAberrationFilter *>(&a)) {
        // Compare the horizontal and vertical displacements of all three channels. Edge extension does not affect group matching.
        const auto &other = static_cast<const ChromaticAberrationFilter &>(b);
        return aberration->redOffset() == other.redOffset() && aberration->greenOffset() == other.greenOffset() &&
               aberration->blueOffset() == other.blueOffset();
    }
    if (const auto *colorMap = dynamic_cast<const LuminanceColorMapFilter *>(&a)) {
        // Compare the color map by identity and the remaining parameters by value.
        const auto &other = static_cast<const LuminanceColorMapFilter &>(b);
        return colorMap->colorMap() == other.colorMap() &&
               static_cast<float>(colorMap->amount()) == static_cast<float>(other.amount()) &&
               static_cast<float>(colorMap->overlayOpacity()) == static_cast<float>(other.overlayOpacity()) &&
               colorMap->addColor() == other.addColor() &&
               colorMap->addWhite() == other.addWhite();
    }
    if (dynamic_cast<const VariableBlurFilter *>(&a) || dynamic_cast<const DisplacementMapFilter *>(&a)) {
        return &a == &b;
    }
    return false;
}

bool isOneToOne(const Filter &filter) {
    return dynamic_cast<const ColorAddFilter *>(&filter) ||
           dynamic_cast<const ColorBrightnessFilter *>(&filter) ||
           dynamic_cast<const ColorMatrixFilter *>(&filter) ||
           dynamic_cast<const LuminanceCurveMapFilter *>(&filter) ||
           dynamic_cast<const MultiplyColorFilter *>(&filter) ||
           dynamic_cast<const OpacityPairFilter *>(&filter) ||
           dynamic_cast<const VibrantColorMatrixFilter *>(&filter);
}

double glassFilterMaxDisplacement(const GlassBackgroundInputs &inputs) {
    const double aberration = std::fabs(inputs.aberrationAmount);
    double result = std::fabs(inputs.bleedAmount);
    const double shadow = std::fabs(inputs.shadowAmount);
    if (result < shadow) {
        result = shadow;
    }
    const double inner = aberration + std::fabs(inputs.innerRefractionAmount);
    if (result < inner) {
        result = inner;
    }
    const double outer = aberration + std::fabs(inputs.outerRefractionAmount);
    if (result < outer) {
        result = outer;
    }
    return result;
}

BackdropUpdate::BackdropUpdate(
    BackdropLists &lists, uint32_t seed, double time, PixelBounds bounds, const void *target
)
    : lists_(&lists), seed_(seed), time_(time), bounds_(bounds), target_(target) {}

BackdropRecord *BackdropUpdate::record(NodeID node) {
    for (auto &record : records_) {
        if (record.node == node) {
            return &record;
        }
    }
    return nullptr;
}

BackdropMemberProperties backdropMemberProperties(const BackdropLayer &layer) {
    BackdropMemberProperties properties;
    properties.bounds = layer.getBounds();
    properties.enabled = layer.enabled();
    properties.captureOnly = layer.captureOnly();
    properties.allowsInPlaceFiltering = layer.allowsInPlaceFiltering();
    properties.inverseMeshed = layer.inverseMeshed();
    properties.disableFilterCache = layer.disableFilterCache();
    properties.tracksLuma = layer.tracksLuma();
    properties.zoom = layer.zoom();
    properties.updateRate = layer.updateRate();
    properties.lumaUpdateRate = layer.lumaUpdateRate();
    properties.lumaSubrect = layer.lumaSubrect();
    return properties;
}

BackdropMemberProperties vibrantMemberProperties(std::optional<Rect> coverage) {
    BackdropMemberProperties properties;
    properties.bounds = coverage;
    properties.allowsInPlaceFiltering = true;
    return properties;
}

void BackdropUpdate::prepareLayer(
    const std::shared_ptr<BackdropState> &state,
    const Layer &layer,
    const BackdropMemberProperties &properties,
    NodeID node,
    const ProjectionMatrix &transform,
    const ProjectionBounds &boundingBox,
    bool drawn
) {
    if (!state || !state->group) {
        return;
    }
    // Record the running backdrop order index for this node.
    const uint32_t order = backdropCount_;
    if (!drawn) {
        state->deviceRect = {};
        state->rootBounds = {};
        state->empty = true;
        state->hasMeasuredLuma = false;
        return;
    }
    if (!properties.tracksLuma) {
        state->hasMeasuredLuma = false;
    }
    // Compute the exterior pixel bounds of the node, outsetting by one pixel for antialiased fractional edges.
    bool integral = true;
    PixelBounds rect = exteriorBounds(projectedBounds(boundingBox, transform), &integral);
    if (layer.allowsEdgeAntialiasing() && layer.edgeAntialiasingMask() != 0 && !integral) {
        rect = rect.grownByAPixel();
    }
    // Clip to the update bounds. A capture-only member contributes to the visible region only when it tracks luminance.
    const PixelBounds region = intersected(rect, bounds_);
    const bool captures = !properties.captureOnly || properties.tracksLuma;
    const PixelBounds visible = captures ? region : PixelBounds{};

    auto &group = *state->group;
    if (group.updateSeed == 0 || group.updateSeed == seed_) {
        // Initialize group accumulators on the first member seen in this update.
        if (group.updateSeed == seed_) {
            unite(group.visibleRegion, visible, false);
        } else {
            group.mergedFilters = layer.filters();
            group.visibleRegion.clear();
            group.keepsCaptureInDrawOrder = false;
            group.retainsSharedInput = false;
            unite(group.visibleRegion, visible, false);
            group.updateSeed = seed_;
            group.minimumBlurRadius = FLT_MAX;
            group.maximumBlurRadius = 0;
            group.maximumDisplacement = 0;
            group.drawsBlurFill = false;
            group.tracksLuma = false;
        }
        if (properties.disableFilterCache) {
            group.mergedFilters.clear();
        }
        // Keep only the common leading filter prefix shared by all group members.
        const auto &filters = layer.filters();
        if (filters.empty()) {
            group.mergedFilters.clear();
        } else if (!group.mergedFilters.empty()) {
            const size_t count = std::min(filters.size(), group.mergedFilters.size());
            size_t matched = 0;
            while (matched < count && filtersMerge(*filters[matched], *group.mergedFilters[matched])) {
                ++matched;
            }
            group.mergedFilters.resize(matched);
        }
        // Look up or register this member's item; adding a member invalidates cached captures.
        auto found = std::find_if(group.items.begin(), group.items.end(), [&](const auto &item) {
            return item.state == state.get();
        });
        if (found == group.items.end()) {
            group.items.push_back({});
            found = group.items.end() - 1;
            found->state = state.get();
            group.needsRecapture = true;
        }
        auto &item = *found;
        // Allow in-place filtering when permitted and every filter in the chain is pointwise.
        auto &draw = state->filterDraw;
        if (draw.layer.lock().get() != &layer || draw.revision != layer.localRevision()) {
            draw = {};
            draw.layer = layer.weak_from_this();
            draw.revision = layer.localRevision();
            for (const auto &filter : filters) {
                draw.oneToOne &= isOneToOne(*filter);
                if (const auto *glass = dynamic_cast<const GlassBackgroundFilter *>(filter.get())) {
                    const auto &inputs = glass->inputs();
                    const GlassBlurRadii radii = glassBlurRadii(inputs);
                    draw.blurFill |= radii.fill;
                    draw.minimumBlurRadius = std::min(draw.minimumBlurRadius, (float)radii.smallest);
                    draw.maximumBlurRadius = std::max(draw.maximumBlurRadius, (float)radii.largest);
                    draw.maximumDisplacement = std::max(draw.maximumDisplacement, (float)glassFilterMaxDisplacement(inputs));
                }
            }
        }
        item.inPlace = properties.allowsInPlaceFiltering && !properties.inverseMeshed && draw.oneToOne;
        group.tracksLuma |= properties.tracksLuma;
        item.node = node;
        item.seed = seed_;
        item.order = order;
        item.transform = transform;
        item.inputBounds = Rect{};
        item.deviceRegion = region;
        item.rect = captures ? properties.bounds.value_or(Rect{}) : Rect{};
        item.backgroundColor = layer.backgroundColor();
        // Accumulate glass blur radii and displacement across group members.
        group.drawsBlurFill |= draw.blurFill;
        group.minimumBlurRadius = std::min(group.minimumBlurRadius, draw.minimumBlurRadius);
        group.maximumBlurRadius = std::max(group.maximumBlurRadius, draw.maximumBlurRadius);
        group.maximumDisplacement = std::max(group.maximumDisplacement, draw.maximumDisplacement);
        // Abort filter merging when the blur's input bounds equal the layer's bounds.
        if (layer.bounds() == item.inputBounds) {
            group.mergedFilters.clear();
        }
    }
    // Update the member's projected rectangles; any change triggers a group recapture.
    const auto bounds = properties.bounds.value_or(Rect{});
    const PixelBounds rootBounds =
        exteriorBounds(projectedBounds({ProjectionBoundsKind::Finite, bounds}, transform));
    if (state->deviceRect != rect || state->rootBounds != rootBounds) {
        state->deviceRect = rect;
        state->rootBounds = rootBounds;
        group.needsRecapture = true;
    }
    state->empty = std::min(rect.width, rect.height) < 1;

    // The update record, and whether the state is due.
    if (record(node)) {
        return;
    }
    BackdropRecord created;
    created.node = node;
    created.state = state;
    created.index = ++backdropCount_;
    created.captureOnly = properties.captureOnly;
    created.enabled = properties.enabled;
    created.zoom = (float)properties.zoom;
    created.rate = std::max((float)properties.updateRate - kUpdateRateSlackSeconds, 0.0f);
    const double elapsed = time_ >= state->lastCaptureTime ? time_ - state->lastCaptureTime : 0;
    if (elapsed >= created.rate) {
        state->dueSeed = seed_;
    }
    records_.push_back(std::move(created));
}

void BackdropUpdate::invalidateBackdrops(
    PixelBounds damage, const BackdropState *source, uint32_t before, NodeID firstAffected
) {
    if (!hasArea(damage)) {
        return;
    }
    for (auto &record : records_) {
        if (record.occluded && record.index <= before) {
            continue;
        }
        auto &state = *record.state;
        auto &group = *state.group;
        if (group.retainsSharedInput) {
            continue;
        }
        // The input is sampled before its member draws. A later independent leaf can change
        // the displayed frame without changing any sample of a capture whose members all precede
        // `firstAffected`; changes to an optical field or filter source pull `firstAffected` to or
        // before the consumer.
        if (record.node < firstAffected &&
            group.buffer && group.buffer->target == target_ && group.buffer->output &&
            group.buffer->persistent && !group.buffer->captureRegion.empty() &&
            group.buffer->captureRegion == group.visibleRegion) {
            bool allPreceding = !group.items.empty();
            const BackdropGroup::Item *capturingItem = nullptr;
            NodeID earliestVisible = noNode;
            for (const auto &item : group.items) {
                if (item.seed != seed_ || item.node == noNode) {
                    continue;
                }
                if (item.node >= firstAffected) {
                    allPreceding = false;
                    break;
                }
                if (hasArea(item.deviceRegion)) {
                    earliestVisible = std::min(earliestVisible, item.node);
                }
                if (item.state && item.state->layerID == group.buffer->capturingLayerID) {
                    capturingItem = &item;
                }
            }
            if (allPreceding && capturingItem &&
                (earliestVisible == noNode || capturingItem->node <= earliestVisible) &&
                capturingItem->transform == group.buffer->geometry.bufferTransform) {
                group.buffer->capturingNode = capturingItem->node;
                if (hasArea(intersected(damage, state.rootBounds))) {
                    group.keepsCaptureInDrawOrder = true;
                }
                continue;
            }
        }
        auto &entry = damage_[&group];
        if (!entry.empty() && group.visibleRegion == entry) {
            if (record.enabled) {
                record.damage = regionBounds(entry);
            }
            continue;
        }
        if (source && source->group.get() == &group) {
            continue;
        }
        const float scale = std::clamp(group.scale(), 0.01f, 1.0f);
        PixelBounds reached = intersected(damage, state.rootBounds);
        if (!hasArea(reached)) {
            continue;
        }
        reached = outsetBounds(reached, scaledDamageOutset(scale));
        if (state.dueSeed != seed_) {
            // Defer recapture until a subsequent frame reaches the next scheduled update interval.
            state.pending = true;
            continue;
        }
        if (record.enabled) {
            record.damage = unitedBounds(record.damage, reached);
        }
        unite(entry, reached, true);
    }
}

void BackdropUpdate::addedAllContexts() {
    // Pending states that became due recapture their group's visible region.
    for (const auto &record : records_) {
        auto &state = *record.state;
        auto &group = *state.group;
        if (state.pending && state.dueSeed == seed_ && !group.visibleRegion.empty()) {
            // Invalidate the intersection with the root bounds of each visible backdrop record.
            const BackdropRegion visible = group.visibleRegion;
            for (auto &other : records_) {
                if (other.captureOnly) {
                    continue;
                }
                auto &otherState = *other.state;
                const BackdropRegion reached = intersectedRegion(visible, otherState.rootBounds);
                if (reached.empty()) {
                    continue;
                }
                if (otherState.dueSeed != seed_) {
                    otherState.pending = true;
                    continue;
                }
                if (other.enabled) {
                    other.damage = unitedBounds(other.damage, regionBounds(reached));
                }
                auto &entry = damage_[otherState.group.get()];
                for (const auto &rect : reached) {
                    unite(entry, rect, true);
                }
            }
            unite(group.recaptureRegion, regionBounds(visible), false);
        }
    }
    // Once per group: items, master, group rect, containment and the recapture triggers.
    for (const auto &record : records_) {
        auto &group = *record.state->group;
        if (group.updateSeed != seed_ || group.finalizeSeed == seed_) {
            continue;
        }
        bool recapture = group.needsRecapture;
        group.needsRecapture = false;
        group.finalizeSeed = seed_;
        const auto mergedCount = (uint32_t)group.mergedFilters.size();
        if (group.mergedFilterCount != mergedCount) {
            recapture = true;
        }
        group.mergedFilterCount = mergedCount;
        if (target_ && (!group.buffer || group.buffer->target != target_)) {
            recapture = true;
        }
        const size_t before = group.items.size();
        std::erase_if(group.items, [this](const auto &item) {
            return item.seed != seed_ || item.node == noNode;
        });
        recapture |= group.items.size() != before;
        std::sort(group.items.begin(), group.items.end(), [](const auto &a, const auto &b) {
            return a.order < b.order;
        });
        Rect groupRect;
        if (!group.items.empty()) {
            auto &master = group.items.back();
            groupRect = master.rect;
            const bool anyReplay = std::any_of(group.items.begin(), group.items.end(), [](const auto &item) {
                return item.state && item.state->isSubState;
            });
            const auto &masterRegion = master.deviceRegion;
            for (size_t index = 0; index + 1 < group.items.size(); ++index) {
                auto &item = group.items[index];
                const Rect mapped = mappedRect(item.rect, item.transform, master.transform);
                if (rectHasArea(mapped)) {
                    groupRect = rectHasArea(groupRect) ? united(groupRect, mapped) : mapped;
                }
                item.contained =
                    !anyReplay && masterRegion.width > 0 && masterRegion.height > 0 &&
                    item.deviceRegion.width >= 0 && item.deviceRegion.height >= 0 &&
                    item.deviceRegion.x >= masterRegion.x && item.deviceRegion.y >= masterRegion.y &&
                    masterRegion.x + masterRegion.width >= item.deviceRegion.x + item.deviceRegion.width &&
                    masterRegion.y + masterRegion.height >= item.deviceRegion.y + item.deviceRegion.height;
            }
        }
        recapture |= !(groupRect == group.groupRect);
        group.groupRect = groupRect;
        if (recapture || (!group.buffer && !group.filtersInPlace)) {
            group.recaptureRegion = group.visibleRegion;
        }
    }
    // The damage entries join the groups' recapture regions.
    for (const auto &[group, entry] : damage_) {
        if (entry.empty()) {
            continue;
        }
        auto &recapture = const_cast<BackdropGroup *>(group)->recaptureRegion;
        for (const auto &rect : entry) {
            unite(recapture, rect, false);
        }
    }
    for (auto &record : records_) {
        record.recaptures = !record.state->group->recaptureRegion.empty();
    }
}

void BackdropUpdate::finish() {
    std::vector<std::shared_ptr<BackdropState>> states;
    states.reserve(records_.size());
    for (const auto &record : records_) {
        states.push_back(record.state);
    }
    lists_->finishUpdate(states, seed_, target_);
}

} // namespace ipr::rendering
