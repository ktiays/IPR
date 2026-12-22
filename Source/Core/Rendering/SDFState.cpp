//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/SDFState.h"
#include "Rendering/SDFField.h"
#include "Rendering/SceneSnapshot.h"
#include "Scene/PortalLayer.h"
#include "Scene/SDFElementLayer.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace ipr::rendering {

Point transformAxisScales(const ProjectionMatrix &transform) {
    double x = transform[0] * transform[0] + transform[1] * transform[1];
    double y = transform[3] * transform[3] + transform[4] * transform[4];
    const double w = transform[8];
    if (w != 1.0) {
        x *= 1.0 / (w * w);
        y *= 1.0 / (w * w);
    }
    if (x != 1.0 || y != 1.0) {
        x = std::sqrt(x);
        y = std::sqrt(y);
    }
    return {x, y};
}

SDFState::SDFState(uint64_t layer, float padding) {
    copies_.push_back({layer, padding});
}

void SDFState::addCopy(uint64_t layer, float padding) {
    auto found = std::find_if(copies_.begin(), copies_.end(), [&](const PortalCopy &copy) { return copy.layer == layer; });
    if (found == copies_.end()) {
        copies_.push_back({layer, padding});
    } else {
        found->padding = padding;
    }
    if (padding > largestPadding_) {
        largestPadding_ = padding;
    }
}

void SDFState::removeCopy(uint64_t layer) {
    // Keep the first copy (the state's own layer) in place with zero padding; swap-remove others.
    auto found = std::find_if(copies_.begin(), copies_.end(), [&](const PortalCopy &copy) { return copy.layer == layer; });
    if (found == copies_.end()) {
        return;
    }
    const float removed = found->padding;
    if (found == copies_.begin()) {
        found->padding = 0;
    } else {
        *found = copies_.back();
        copies_.pop_back();
    }
    if (removed >= largestPadding_) {
        float largest = 0;
        for (const auto &copy : copies_) {
            largest = std::max(largest, copy.padding);
        }
        largestPadding_ = largest;
    }
}

void SDFState::updateCacheEligible(
    double time,
    const ProjectionMatrix &transform,
    const PixelBounds &bounds,
    const Rect &rect,
    uint64_t limit,
    bool cacheEnabled
) {
    if (nested_) {
        cacheEligible_ = false;
        return;
    }
    const Point scales = transformAxisScales(transform);
    if (scales.x * rect.size.width > (double)limit || scales.y * rect.size.height > (double)limit) {
        cacheEligible_ = false;
        return;
    }
    bool changed = false;
    if (!(std::abs(rect_.size.width - rect.size.width) <= 1.0 && std::abs(rect_.size.height - rect.size.height) <= 1.0)) {
        rect_ = rect;
        changed = true;
    }
    if (std::abs(static_cast<int64_t>(bounds_.width) - static_cast<int64_t>(bounds.width)) > 1 ||
        std::abs(static_cast<int64_t>(bounds_.height) - static_cast<int64_t>(bounds.height)) > 1) {
        bounds_ = bounds;
        changed = true;
    }
    const bool translates = onlyTranslate(transform, transform_);
    transform_ = transform;
    shadowOffset_ = {};
    // The entry records the interval since the last change before a change moves it.
    history_[historyIndex_] = time - lastChange_;
    historyIndex_ = historyIndex_ == 3 ? 0 : historyIndex_ + 1;
    const bool change = changed || !translates;
    if (change) {
        lastChange_ = time;
    }
    bool rested = true;
    for (const double interval : history_) {
        if (!(interval > kSDFCacheRestInterval)) {
            rested = false;
            break;
        }
    }
    cacheEligible_ = rested && elementCount_ >= kSDFElementMinimumCacheCount &&
        copies_.size() >= kSDFDuplicateMinimumCacheCount && cacheEnabled;
    changed_ = change;
}

bool SDFState::takeChanged() {
    const bool changed = changed_;
    changed_ = false;
    return changed;
}

PixelBounds sdfRetainedRegion(const PixelBounds &inputDomain, Point shadowOffset, const ProjectionMatrix &transform) {
    PixelBounds region = inputDomain.grownByAPixel();
    if (shadowOffset.x != 0 || shadowOffset.y != 0) {
        const Point scales = transformAxisScales(transform);
        if (region.width > 0 && region.height > 0) {
            const int32_t moveX = (int32_t)std::ceil(shadowOffset.x * scales.x);
            const int32_t moveY = (int32_t)std::ceil(shadowOffset.y * scales.y);
            const int32_t minX = std::min(region.x, region.x + moveX);
            const int32_t minY = std::min(region.y, region.y + moveY);
            const int32_t maxX = std::max(region.x + region.width, region.x + moveX + region.width);
            const int32_t maxY = std::max(region.y + region.height, region.y + moveY + region.height);
            region = {minX, minY, maxX - minX, maxY - minY};
        }
    }
    return region;
}

PixelBounds sdfRetainedAllocation(const PixelBounds &region) {
    return {region.x, region.y, (int32_t)(((uint32_t)region.width + 63u) & ~63u), (int32_t)(((uint32_t)region.height + 63u) & ~63u)};
}

std::array<int32_t, 2> sdfRetainedPosition(const Rect &layerBounds, const ProjectionMatrix &transform) {
    const auto mapped = projectedBounds({ProjectionBoundsKind::Finite, layerBounds}, transform);
    Point origin{transform[6], transform[7]};
    if (mapped.kind == ProjectionBoundsKind::Finite) {
        origin = mapped.rect.origin;
    }
    return {(int32_t)std::round(origin.x), (int32_t)std::round(origin.y)};
}

std::shared_ptr<CachedSurface> sdfRetainSurface(
    SurfaceCache &cache,
    const SDFElementGroupNode &group,
    const PixelBounds &inputDomain,
    const ProjectionMatrix &transform,
    const Rect &layerBounds,
    const std::function<std::shared_ptr<CachedSurface>(const PixelBounds &allocation)> &draw,
    SDFRetainOutcome &outcome
) {
    SurfaceCache::Item *item = cache.cacheFetch(group.key.id, group.key.version);
    if (!item) {
        outcome = SDFRetainOutcome::Uncached;
        return nullptr;
    }
    const auto position = sdfRetainedPosition(layerBounds, transform);
    const PixelBounds region = sdfRetainedRegion(inputDomain, group.shadowOffset, transform);
    if (!group.forcedRedraw) {
        if (auto surface = cache.cacheGetSurface(*item, region, transform)) {
            surface->bounds.x = position[0] + surface->offsetX;
            surface->bounds.y = position[1] + surface->offsetY;
            outcome = SDFRetainOutcome::Reused;
            return surface;
        }
    }
    const PixelBounds allocation = sdfRetainedAllocation(region);
    auto surface = draw(allocation);
    if (surface) {
        surface->bounds = allocation;
        surface->offsetX = allocation.x - position[0];
        surface->offsetY = allocation.y - position[1];
    }
    cache.cacheSetSurface(*item, surface);
    item->transform = transform;
    const Point translation = transformTranslation(transform);
    item->region = {(int32_t)((double)region.x - translation.x), (int32_t)((double)region.y - translation.y), region.width,
        region.height};
    if (!surface) {
        outcome = SDFRetainOutcome::Uncached;
        return nullptr;
    }
    outcome = item->surface == surface ? SDFRetainOutcome::Stored : SDFRetainOutcome::Drawn;
    return surface;
}

uint16_t countSDFElementLayers(const Layer &layer) {
    // Skip zero-opacity layers when counting SDF elements.
    if (!(layer.opacity() > 0)) {
        return 0;
    }
    uint16_t count = dynamic_cast<const SDFElementLayer *>(&layer) != nullptr ? 1 : 0;
    for (const auto &sublayer : layer.sublayers()) {
        count = (uint16_t)(count + countSDFElementLayers(*sublayer));
    }
    return count;
}

void SDFStates::prepareLayer(const SDFLayer &layer, bool interframeCacheEnabled) {
    auto &data = layers_[layer.renderID()];
    if (data.cacheId == 0) {
        data.cacheId = ++nextCacheId_;
        data.version = updateSeed_;
    }
    if (data.version == 0) {
        return;
    }
    const auto &state = data.state;
    if (const auto target = state->target()) {
        target->removeCopy(layer.renderID());
        state->setTarget(nullptr);
    }
    state->addCopy(layer.renderID(), (float)sdfPadding(layer).outer);
    state->setElementCount(countSDFElementLayers(layer));
    // The version follows the update that changed the layer's subtree: its raster revision moves
    // with every change of the layer and its sublayers but not with its own position, transform or
    // opacity (`Layer::didChange`).
    const bool subtreeChanged = data.object != &layer || data.rasterRevision != layer.rasterRevision();
    if (!interframeCacheEnabled || subtreeChanged) {
        data.version = updateSeed_;
    }
    data.object = &layer;
    data.rasterRevision = layer.rasterRevision();
    state->setVersion(data.version);
}

void SDFStates::prepareSDFPortalSubtree(const SDFLayer &copy, const SDFLayer &source) {
    if (&copy == &source) {
        return;
    }
    auto copyData = layers_.find(copy.renderID());
    auto sourceData = layers_.find(source.renderID());
    if (copyData == layers_.end() || sourceData == layers_.end() || copyData->second.cacheId == 0 ||
        sourceData->second.cacheId == 0) {
        return;
    }
    const auto &copyState = copyData->second.state;
    const auto &sourceState = sourceData->second.state;
    const auto target = sourceState->target() ? sourceState->target() : sourceState;
    const auto current = copyState->target() ? copyState->target() : copyState;
    if (target != current) {
        current->removeCopy(copy.renderID());
        if (copyState->target() != target) {
            copyState->setTarget(target);
        }
    }
    target->addCopy(copy.renderID(), (float)sdfPadding(copy).outer);
    copyData->second.cacheId = sourceData->second.cacheId;
    copyData->second.version = 0;
}

void SDFStates::prepare(const SceneSnapshot &scene, bool interframeCacheEnabled) {
    updateSeed_ += 1;
    if (updateSeed_ == 0) {
        updateSeed_ = 1;
    }
    const auto &layers = scene.layers();
    std::unordered_set<uint64_t> present;
    for (const NodeID node : scene.fieldAndPortalNodes()) {
        if (scene.nodes()[node].drawsField) {
            const auto *field = static_cast<const SDFLayer *>(layers[node].get());
            present.insert(field->renderID());
            auto &data = layers_[field->renderID()];
            if (!data.state) {
                data.state = std::make_shared<SDFState>(field->renderID(), 0.0f);
            }
        }
    }
    for (auto it = layers_.begin(); it != layers_.end();) {
        if (present.contains(it->first)) {
            ++it;
            continue;
        }
        if (const auto target = it->second.state ? it->second.state->target() : nullptr) {
            target->removeCopy(it->first);
        }
        it = layers_.erase(it);
    }
    for (const NodeID node : scene.fieldAndPortalNodes()) {
        const auto &layer = layers[node];
        if (scene.nodes()[node].drawsField) {
            prepareLayer(static_cast<const SDFLayer &>(*layer), interframeCacheEnabled);
            continue;
        }
        const auto *portal = static_cast<const PortalLayer *>(layer.get());
        // The portal's superlayer node and its source's superlayer, both SDF layers.
        const NodeID parent = scene.parentNode(node);
        const auto source = portal->sourceLayer();
        if (parent == noNode || !source) {
            continue;
        }
        const auto *copy = dynamic_cast<const SDFLayer *>(layers[parent].get());
        const auto *sourceField = dynamic_cast<const SDFLayer *>(source->superlayer());
        if (copy && sourceField) {
            prepareSDFPortalSubtree(*copy, *sourceField);
        }
    }
    for (const NodeID node : scene.fieldAndPortalNodes()) {
        if (!scene.nodes()[node].drawsField) {
            continue;
        }
        const auto &field = static_cast<const SDFLayer &>(*layers[node]);
        for (NodeID ancestor = scene.parentNode(node); ancestor != noNode; ancestor = scene.parentNode(ancestor)) {
            if (scene.nodes()[ancestor].drawsField) {
                if (const auto state = sharedState(field)) {
                    state->setNested();
                }
                break;
            }
        }
    }
}

std::shared_ptr<SDFState> SDFStates::sharedState(const SDFLayer &layer) const {
    const auto found = layers_.find(layer.renderID());
    if (found == layers_.end() || !found->second.state) {
        return nullptr;
    }
    const auto &state = found->second.state;
    return state->target() ? state->target() : state;
}

uint32_t SDFStates::cacheId(const SDFLayer &layer) const {
    const auto found = layers_.find(layer.renderID());
    return found == layers_.end() ? 0 : found->second.cacheId;
}

uint32_t SDFStates::version(const SDFLayer &layer) const {
    const auto found = layers_.find(layer.renderID());
    return found == layers_.end() ? 0 : found->second.version;
}

void SDFStates::clear() {
    layers_.clear();
}

ProjectionMatrix destinationTransform(const SceneSnapshot &scene, NodeID node, double renderScale) {
    std::vector<NodeID> path;
    for (NodeID current = node; current != noNode && current != 0; current = scene.parentNode(current)) {
        path.push_back(current);
    }
    const auto &layers = scene.layers();
    const Rect rootBounds = layers.empty() ? Rect{} : layers.front()->bounds();
    ProjectionMatrix matrix{renderScale, 0, 0, 0, renderScale, 0, -rootBounds.origin.x * renderScale,
        -rootBounds.origin.y * renderScale, 1};
    for (auto it = path.rbegin(); it != path.rend(); ++it) {
        matrix = multiply(
            matrix, projection(scene.geometryTransform(*it), scene.anchor(*it), scene.position(*it))
        );
    }
    return matrix;
}

PixelBounds roundedOutPixelBounds(const ProjectionBounds &bounds, const ProjectionMatrix &transform) {
    const auto mapped = projectedBounds(bounds, transform);
    if (mapped.kind != ProjectionBoundsKind::Finite) {
        return {};
    }
    const double minX = std::floor(mapped.rect.origin.x);
    const double minY = std::floor(mapped.rect.origin.y);
    const double maxX = std::ceil(mapped.rect.origin.x + mapped.rect.size.width);
    const double maxY = std::ceil(mapped.rect.origin.y + mapped.rect.size.height);
    return {(int32_t)minX, (int32_t)minY, (int32_t)(maxX - minX), (int32_t)(maxY - minY)};
}

} // namespace ipr::rendering
