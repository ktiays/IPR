//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/Projection.h"
#include "Rendering/SceneComposition.h"
#include "Rendering/SurfaceCache.h"
#include "Scene/SDFLayer.h"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

namespace ipr::rendering {

class SceneSnapshot;

inline constexpr size_t kSDFDuplicateMinimumCacheCount = 2;
inline constexpr size_t kSDFElementMinimumCacheCount = 1;
/// The rest each of the last four updates must follow the last change by (quarter-second dwell).
inline constexpr double kSDFCacheRestInterval = 0.25;
inline constexpr uint64_t kSDFCacheSizeLimitCeiling = 8192;
/// The inner padding a cached field is drawn with.
inline constexpr double kSDFCachedInnerPadding = 4096;

Point transformAxisScales(const ProjectionMatrix &transform);

class SDFState {
public:
    /// One layer drawing the state's field and the outer padding it draws it with
    /// (`SDFState::PortalCopy`).
    struct PortalCopy {
        uint64_t layer = 0;
        float padding = 0;
    };

    explicit SDFState(uint64_t layer, float padding);

    void addCopy(uint64_t layer, float padding);

    /// Removes `layer` from the copy list (keeping the first entry with zero padding) and
    /// recomputes `largestPadding` if the removed entry held the maximum.
    void removeCopy(uint64_t layer);

    void updateCacheEligible(
        double time,
        const ProjectionMatrix &transform,
        const PixelBounds &bounds,
        const Rect &rect,
        uint64_t limit,
        bool cacheEnabled
    );

    /// Whether the field is retained for this render.
    bool cacheEligible() const { return cacheEligible_; }
    bool takeChanged();
    /// Whether a copy lies inside another SDF layer's subtree; never cleared.
    bool nested() const { return nested_; }
    void setNested() { nested_ = true; }
    /// Version of the source's field, stored in the high word of the cache key.
    uint32_t version() const { return version_; }
    void setVersion(uint32_t version) { version_ = version; }
    /// Shadow offset in points; cleared by every `updateCacheEligible`.
    Point shadowOffset() const { return shadowOffset_; }
    void setShadowOffset(Point offset) { shadowOffset_ = offset; }
    /// Number of element layers in the source's subtree.
    uint16_t elementCount() const { return elementCount_; }
    void setElementCount(uint16_t count) { elementCount_ = count; }
    /// Largest outer padding across all copies.
    float largestPadding() const { return largestPadding_; }
    size_t copyCount() const { return copies_.size(); }
    const std::vector<PortalCopy> &copies() const { return copies_; }
    const std::shared_ptr<SDFState> &target() const { return target_; }
    void setTarget(std::shared_ptr<SDFState> target) { target_ = std::move(target); }

private:
    std::shared_ptr<SDFState> target_;
    std::vector<PortalCopy> copies_;
    PixelBounds bounds_{};
    Rect rect_{};
    std::array<double, 4> history_{};
    double lastChange_ = 0;
    size_t historyIndex_ = 0;
    uint32_t version_ = 0;
    Point shadowOffset_{};
    ProjectionMatrix transform_{1, 0, 0, 0, 1, 0, 0, 0, 1};
    uint16_t elementCount_ = 0;
    bool cacheEligible_ = false;
    bool changed_ = false;
    bool nested_ = false;
    float largestPadding_ = 0;
};

/// The key of a retained field: the source layer's cache id and its state's version.
struct SDFCacheKey {
    uint32_t id = 0;
    uint32_t version = 0;
};

struct SDFElementGroupNode {
    SDFCacheKey key;
    /// The glass's shadow offset in points.
    Point shadowOffset;
    /// Whether to draw the surface again even when a cached surface exists.
    bool forcedRedraw = false;
};

PixelBounds sdfRetainedRegion(const PixelBounds &inputDomain, Point shadowOffset, const ProjectionMatrix &transform);

/// The allocation for `region`: its origin, its size rounded up to a multiple of 64.
PixelBounds sdfRetainedAllocation(const PixelBounds &region);

/// The rounded position a retained surface moves with: the origin of `layerBounds` through `transform`'s
/// bounding box, each coordinate rounded half away from zero.
std::array<int32_t, 2> sdfRetainedPosition(const Rect &layerBounds, const ProjectionMatrix &transform);

enum class SDFRetainOutcome : uint8_t {
    /// No item: the field is drawn as without the group.
    Uncached,
    /// The stored surface was used.
    Reused,
    /// A surface was drawn and stored.
    Stored,
    /// A surface was drawn and used this render only (the store failed).
    Drawn,
};

std::shared_ptr<CachedSurface> sdfRetainSurface(
    SurfaceCache &cache,
    const SDFElementGroupNode &group,
    const PixelBounds &inputDomain,
    const ProjectionMatrix &transform,
    const Rect &layerBounds,
    const std::function<std::shared_ptr<CachedSurface>(const PixelBounds &allocation)> &draw,
    SDFRetainOutcome &outcome
);

class SDFStates {
public:
    void prepare(const SceneSnapshot &scene, bool interframeCacheEnabled);

    /// The state `layer` draws, or the shared target state when it is a portal copy.
    /// Null before `prepare` has visited the layer.
    std::shared_ptr<SDFState> sharedState(const SDFLayer &layer) const;

    /// The layer's cache id, the source's for a portal copy; 0 before its first update.
    uint32_t cacheId(const SDFLayer &layer) const;

    /// The layer's own version: 0 before an update with a seed.
    uint32_t version(const SDFLayer &layer) const;

    /// The seed of the last update, from 1.
    uint32_t updateSeed() const { return updateSeed_; }

    void clear();

private:
    struct LayerData {
        std::shared_ptr<SDFState> state;
        uint32_t cacheId = 0;
        uint32_t version = 0;
        /// The layer's raster revision and object at the update that last gave it a version: the
        /// layer's subtree changed when either differs.
        uint64_t rasterRevision = 0;
        const Layer *object = nullptr;
        uint32_t seenSeed = 0;
    };

    void prepareLayer(const SDFLayer &layer, bool interframeCacheEnabled);
    void prepareSDFPortalSubtree(const SDFLayer &copy, const SDFLayer &source);

    std::unordered_map<uint64_t, LayerData> layers_;
    uint32_t nextCacheId_ = 0;
    uint32_t updateSeed_ = 0;
};

/// Counts element layers in `layer`'s subtree through direct sublayers, skipping zero-opacity layers.
uint16_t countSDFElementLayers(const Layer &layer);

/// The transform from `node`'s layer to the destination's pixels: the root's bounds origin at
/// pixel zero under `renderScale`, each layer placed by its frame transform, a portal's replay root
/// by its replay placement.
ProjectionMatrix destinationTransform(const SceneSnapshot &scene, NodeID node, double renderScale);

/// `rect` through `transform`, rounded out to whole pixels; empty when it does not map to a finite
/// rectangle.
PixelBounds roundedOutPixelBounds(const ProjectionBounds &bounds, const ProjectionMatrix &transform);

} // namespace ipr::rendering
