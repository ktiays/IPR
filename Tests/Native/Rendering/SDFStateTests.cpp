//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/SDFState.h"
#include "Rendering/SceneSnapshot.h"
#include "Scene/Filter.h"
#include "Rendering/SurfaceCache.h"
#include "Scene/PortalLayer.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>

using namespace ipr::rendering;

#include "Support/TestSupport.h"
using iprtest::require;

namespace {

const ProjectionMatrix kIdentity{1, 0, 0, 0, 1, 0, 0, 0, 1};
const ipr::Rect kRect{0, 0, 100, 50};
const PixelBounds kBounds{0, 0, 100, 50};

ProjectionMatrix translated(double x, double y) {
    return {1, 0, 0, 0, 1, 0, x, y, 1};
}

/// A state with `copies` copies and one element.
SDFState stateWithCopies(size_t copies) {
    SDFState state(1, 0);
    for (size_t copy = 1; copy < copies; ++copy) {
        state.addCopy(1 + copy, 0);
    }
    state.setElementCount(1);
    return state;
}

void update(
    SDFState &state,
    double time,
    const ProjectionMatrix &transform = kIdentity,
    const ipr::Rect &rect = kRect,
    const PixelBounds &bounds = kBounds,
    bool enabled = true
) {
    state.updateCacheEligible(time, transform, bounds, rect, 8192, enabled);
}

} // namespace

static void eligibilityNeedsTwoCopiesAndFourRestedUpdates() {
    SDFState single = stateWithCopies(1);
    for (int frame = 0; frame < 12; ++frame) {
        update(single, frame * 0.4);
        require(!single.cacheEligible(), "one copy is never cached");
    }
    SDFState pair = stateWithCopies(2);
    // The first update is a change (the stored rectangle starts empty); its entry is the time since
    // zero, so it counts only for a time above 0.25.
    update(pair, 0.0);
    require(!pair.cacheEligible() && pair.takeChanged(), "the first update changes");
    update(pair, 0.4);
    update(pair, 0.8);
    update(pair, 1.2);
    require(!pair.cacheEligible(), "four entries, the first of which is zero");
    update(pair, 1.6);
    require(pair.cacheEligible() && !pair.takeChanged(), "the fifth update has four rested entries");
    SDFState tight = stateWithCopies(2);
    update(tight, 0.0);
    // At 60 Hz the updates at 16/60 s and later follow the change by more than 0.25 s; the fourth
    // of them makes the state eligible.
    for (int frame = 1; frame <= 18; ++frame) {
        update(tight, frame / 60.0);
        require(!tight.cacheEligible(), "fewer than four updates rested");
    }
    update(tight, 19 / 60.0);
    require(tight.cacheEligible(), "the fourth rested update makes it eligible");
    SDFState empty = stateWithCopies(2);
    empty.setElementCount(0);
    for (int frame = 0; frame < 8; ++frame) {
        update(empty, frame * 0.5);
    }
    require(!empty.cacheEligible(), "a field without elements is not cached");
    SDFState disabled = stateWithCopies(2);
    for (int frame = 0; frame < 8; ++frame) {
        update(disabled, frame * 0.5, kIdentity, kRect, kBounds, false);
    }
    require(!disabled.cacheEligible(), "disabling the SDF cache suppresses eligibility");
}

// A translation of the stored transform is no change; any other difference, a size change of the
// rectangle above a point or of the bounds above a pixel, is.
static void changesResetTheHistory() {
    SDFState state = stateWithCopies(2);
    for (int frame = 0; frame < 5; ++frame) {
        update(state, frame * 0.5);
    }
    require(state.cacheEligible(), "rested");
    update(state, 2.6, translated(10.5, -3));
    require(state.cacheEligible() && !state.takeChanged(), "a translation is not a change");
    update(state, 2.7, translated(10.5, -3), {0, 0, 101, 50}, {0, 0, 101, 50});
    require(
        state.cacheEligible() && !state.takeChanged(), "a size within a point and a pixel is not a change"
    );
    // The changing update still records the interval since the previous change.
    update(state, 2.8, {1.01, 0, 0, 0, 1, 0, 10.5, -3, 1});
    require(
        state.cacheEligible() && state.takeChanged(),
        "a scale is a change, recorded after the interval before it"
    );
    update(state, 2.85, {1.01, 0, 0, 0, 1, 0, 10.5, -3, 1});
    require(!state.cacheEligible(), "the update after a change is not rested");
    for (int frame = 1; frame <= 4; ++frame) {
        update(state, 2.8 + frame * 0.4, {1.01, 0, 0, 0, 1, 0, 0, 0, 1});
    }
    require(state.cacheEligible(), "rested again");
    update(state, 4.6, {1.01, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, 103, 50});
    require(state.takeChanged(), "a rectangle wider by more than a point changes");
    for (int frame = 1; frame <= 4; ++frame) {
        update(state, 4.6 + frame * 0.4, {1.01, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, 103, 50});
    }
    require(state.cacheEligible(), "rested after the size change");
    update(state, 6.6, {1.01, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, 103, 50}, {0, 0, 100, 52});
    require(state.takeChanged(), "bounds taller by two pixels change");
    update(state, 6.7, {1.01, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, 103, 50}, {0, 0, 100, 53});
    require(!state.takeChanged(), "bounds taller by one pixel more do not");
}

// Nested groups and oversized extents leave the state ineligible without updating it.
static void nestedAndOversizedStatesAreNotEligible() {
    SDFState nested = stateWithCopies(2);
    nested.setNested();
    for (int frame = 0; frame < 8; ++frame) {
        update(nested, frame * 0.5);
    }
    require(!nested.cacheEligible(), "a nested SDF layer is never cached");
    SDFState large = stateWithCopies(2);
    for (int frame = 0; frame < 8; ++frame) {
        large.updateCacheEligible(
            frame * 0.5, {3, 0, 0, 0, 3, 0, 0, 0, 1}, kBounds, {0, 0, 3000, 50}, 8192, true
        );
    }
    require(!large.cacheEligible(), "3 × 3000 pixels exceed the limit");
    for (int frame = 8; frame < 12; ++frame) {
        large.updateCacheEligible(
            frame * 0.5, {2, 0, 0, 0, 2, 0, 0, 0, 1}, kBounds, {0, 0, 3000, 50}, 8192, true
        );
    }
    require(large.cacheEligible(), "2 × 3000 pixels do not; the oversized updates changed nothing");
}

static void copiesKeepTheLargestPadding() {
    SDFState state(1, 0);
    state.addCopy(1, 100);
    state.addCopy(2, 1);
    require(state.copyCount() == 2 && state.largestPadding() == 100, "two copies, the largest padding 100");
    state.addCopy(2, 120);
    require(state.copyCount() == 2 && state.largestPadding() == 120, "a copy's padding is updated in place");
    state.removeCopy(2);
    require(state.copyCount() == 1 && state.largestPadding() == 100, "the largest is recomputed");
    state.removeCopy(1);
    require(state.copyCount() == 1 && state.largestPadding() == 0, "the first copy stays, with zero padding");
}

namespace {

struct TestSurface : CachedSurface {
    int serial = 0;
};

std::shared_ptr<TestSurface> surface(int serial, uint64_t bytes) {
    auto result = std::make_shared<TestSurface>();
    result->serial = serial;
    result->bytes = bytes;
    return result;
}

int serial(const std::shared_ptr<CachedSurface> &surface) {
    return surface ? static_cast<const TestSurface &>(*surface).serial : 0;
}

} // namespace

// Surface cache lookup and update: items by id, a version change drops the
// surface, and a surface is reused under a translation while the request lies in its region grown by a
// pixel.
static void surfaceCacheReusesUnderTranslation() {
    SurfaceCache cache;
    cache.setUpdateSeed(1);
    require(cache.cacheFetch(0, 1) == nullptr, "id 0 has no item");
    auto *item = cache.cacheFetch(7, 1);
    require(item && item->region == PixelBounds::infinite() && !item->surface, "a new item holds nothing");
    cache.cacheSetSurface(*item, surface(1, 1000));
    item->transform = translated(10, 20);
    item->region = {0, 0, 50, 40};
    require(cache.bytes() == 1000, "the stored surface's bytes");
    require(
        serial(cache.cacheGetSurface(*item, {35, 45, 52, 42}, translated(36, 46))) == 1,
        "a request one pixel outside the region, moved with the translation, is inside the grown region"
    );
    require(
        serial(cache.cacheGetSurface(*item, {35, 45, 53, 42}, translated(36, 46))) == 0 && cache.bytes() == 0,
        "a request beyond the grown region drops the surface"
    );
    cache.cacheSetSurface(*item, surface(2, 1000));
    item->transform = translated(10, 20);
    item->region = {0, 0, 50, 40};
    require(
        serial(cache.cacheGetSurface(*item, {10, 20, 50, 40}, {2, 0, 0, 0, 2, 0, 10, 20, 1})) == 0,
        "a transform that is more than a translation drops the surface"
    );
    cache.cacheSetSurface(*item, surface(3, 1000));
    item->transform = kIdentity;
    item->region = {0, 0, 50, 40};
    item = cache.cacheFetch(7, 2);
    require(
        !item->surface && item->region == PixelBounds::infinite() && cache.bytes() == 0,
        "a new version drops the surface and the region"
    );
}

// Evicts from the least recently fetched item, never one fetched in this update;
// `collect` frees items unused for more than 29 updates and while over budget.
static void surfaceCacheBudgetAndCollection() {
    SurfaceCache cache;
    cache.setBudget(3000);
    cache.setUpdateSeed(1);
    cache.cacheSetSurface(*cache.cacheFetch(1, 1), surface(1, 1000));
    cache.setUpdateSeed(2);
    cache.cacheSetSurface(*cache.cacheFetch(2, 1), surface(2, 1000));
    cache.setUpdateSeed(3);
    cache.cacheSetSurface(*cache.cacheFetch(3, 1), surface(3, 1000));
    require(cache.bytes() == 3000 && cache.itemCount() == 3, "three surfaces fill the budget");
    cache.setUpdateSeed(4);
    // Fetching 1 makes it the most recent: 2 is now the least recent.
    cache.cacheFetch(1, 1);
    cache.cacheSetSurface(*cache.cacheFetch(4, 1), surface(4, 1500));
    // 2 and then 3 are freed until 1500 bytes fit; 1, fetched in this update, stops the eviction.
    require(
        cache.itemCount() == 2 && cache.bytes() == 2500 && serial(cache.cacheFetch(1, 1)->surface) == 1,
        "the least recent items go first"
    );
    cache.setUpdateSeed(5);
    // Items 1 and 4 fetched in update 5: the new surface may evict only older ones.
    cache.cacheFetch(1, 1);
    cache.cacheFetch(4, 1);
    cache.cacheSetSurface(*cache.cacheFetch(5, 1), surface(5, 3000));
    require(
        !cache.cacheFetch(5, 1)->surface,
        "nothing fetched in this update is evicted; the surface is not stored"
    );
    for (uint32_t seed = 6; seed <= 34; ++seed) {
        cache.setUpdateSeed(seed);
        cache.cacheFetch(1, 1);
    }
    cache.setUpdateSeed(35);
    cache.collect(false);
    require(
        cache.itemCount() == 1 && serial(cache.cacheFetch(1, 1)->surface) == 1,
        "items unused for more than 29 updates are freed"
    );
    cache.setBudget(500);
    cache.collect(false);
    require(cache.itemCount() == 0 && cache.bytes() == 0, "an item over budget is freed");
}

static void retainedSurfaceRegionAndPlacement() {
    require(
        sdfRetainedRegion({10, 20, 30, 40}, {0, 0}, kIdentity) == PixelBounds{9, 19, 32, 42},
        "grown by a pixel"
    );
    require(
        sdfRetainedRegion({10, 20, 30, 40}, {0, 10}, {2, 0, 0, 0, 2, 0, 0, 0, 1}) ==
            PixelBounds{9, 19, 32, 62},
        "united with itself 20 pixels lower at scale 2"
    );
    require(
        sdfRetainedRegion({10, 20, 30, 40}, {-0.25, 0}, kIdentity) == PixelBounds{9, 19, 32, 42},
        "the offset rounds up: a quarter pixel left is none"
    );
    require(sdfRetainedAllocation({9, 19, 32, 65}) == PixelBounds{9, 19, 64, 128}, "sizes rounded up to 64");
    SurfaceCache cache;
    cache.setUpdateSeed(1);
    int draws = 0;
    const auto draw = [&](const PixelBounds &) -> std::shared_ptr<CachedSurface> {
        draws += 1;
        return surface(draws, 64 * 64 * 8);
    };
    SDFElementGroupNode group{{3, 1}, {0, 0}, false};
    SDFRetainOutcome outcome;
    auto first = sdfRetainSurface(
        cache, group, {10, 10, 20, 20}, translated(10.4, 10.4), {0, 0, 10, 10}, draw, outcome
    );
    require(
        outcome == SDFRetainOutcome::Stored && first->bounds == PixelBounds{9, 9, 64, 64} &&
            first->offsetX == -1,
        "drawn over the allocation, offset from the rounded position 10"
    );
    cache.setUpdateSeed(2);
    auto second = sdfRetainSurface(
        cache, group, {13, 10, 20, 20}, translated(13.6, 10.4), {0, 0, 10, 10}, draw, outcome
    );
    require(
        outcome == SDFRetainOutcome::Reused && second == first && second->bounds.x == 13 && draws == 1,
        "a translation moves the surface with the rounded position 14"
    );
    group.forcedRedraw = true;
    sdfRetainSurface(cache, group, {13, 10, 20, 20}, translated(13.6, 10.4), {0, 0, 10, 10}, draw, outcome);
    require(outcome == SDFRetainOutcome::Stored && draws == 2, "the change bit draws again");
    group.forcedRedraw = false;
    group.key.version = 2;
    sdfRetainSurface(cache, group, {13, 10, 20, 20}, translated(13.6, 10.4), {0, 0, 10, 10}, draw, outcome);
    require(outcome == SDFRetainOutcome::Stored && draws == 3, "a new version draws again");
}

static void portalCopiesJoinTheSourceState() {
    auto root = std::make_shared<ipr::Layer>();
    root->setBounds({0, 0, 200, 200});
    auto glass = std::make_shared<ipr::SDFLayer>();
    glass->setEffect(ipr::SDFOutputEffect{});
    glass->setBounds({0, 0, 200, 100});
    auto container = std::make_shared<ipr::Layer>();
    container->setBounds({0, 0, 200, 100});
    auto element = std::make_shared<ipr::SDFElementLayer>();
    element->setBounds({0, 0, 80, 40});
    element->setPosition({60, 40});
    container->addSublayer(element);
    glass->addSublayer(container);
    auto highlight = std::make_shared<ipr::SDFLayer>();
    highlight->setEffect(ipr::SDFKeyFillHighlightEffect{});
    highlight->setBounds({0, 0, 200, 100});
    auto portal = std::make_shared<ipr::PortalLayer>();
    portal->setBounds({0, 0, 200, 100});
    portal->setSourceLayer(container);
    highlight->addSublayer(portal);
    root->addSublayer(glass);
    root->addSublayer(highlight);
    SceneSnapshot scene;
    const auto prepare = [&] {
        scene.beginFrame();
        scene.prepareLayers(
            root, [](const auto &) { return ProjectionBounds{}; }, [](const auto &, const auto &) {}
        );
    };
    prepare();
    SDFStates states;
    states.prepare(scene, true);
    const auto shared = states.sharedState(*glass);
    require(shared && states.sharedState(*highlight) == shared, "the copy draws the source's state");
    require(shared->copyCount() == 2 && shared->elementCount() == 1, "two copies of one element");
    require(
        states.cacheId(*highlight) == states.cacheId(*glass) && states.cacheId(*glass) != 0,
        "the copy takes the source's id"
    );
    require(shared->largestPadding() == 100, "the Output effect's padding (its maximum) is the largest");
    require(
        states.version(*highlight) == 0 && states.version(*glass) != 0,
        "the source owns the version; a joined copy has version zero"
    );
    for (int frame = 0; frame < 6; ++frame) {
        prepare();
        states.prepare(scene, true);
        require(states.version(*highlight) == 0, "the joined copy stays at version zero across updates");
        for (const auto &field : {glass, highlight}) {
            if (states.version(*field) != 0) {
                const PixelBounds damage =
                    field == glass ? PixelBounds{-100, -100, 400, 300} : PixelBounds{-1, -1, 202, 102};
                update(*states.sharedState(*field), frame * 0.5, kIdentity, field->bounds(), damage);
            }
        }
    }
    require(
        shared->cacheEligible(), "different source and copy padding must not prevent resting eligibility"
    );
    const uint32_t version = shared->version();
    prepare();
    states.prepare(scene, true);
    require(
        states.sharedState(*highlight) == shared && shared->copyCount() == 2 && shared->version() == version,
        "the join holds across updates; nothing changed"
    );
    glass->setPosition({30, 30});
    prepare();
    states.prepare(scene, true);
    require(shared->version() == version, "moving the SDF layer keeps the version");
    element->setBounds({0, 0, 90, 40});
    prepare();
    states.prepare(scene, true);
    require(
        shared->version() == states.updateSeed() && shared->version() != version,
        "an element's change gives a new version"
    );
    const uint32_t changed = shared->version();
    states.prepare(scene, false);
    require(
        shared->version() == states.updateSeed() && shared->version() != changed,
        "disabling interframe SDF caching bumps version every update"
    );
    highlight->removeFromSuperlayer();
    prepare();
    states.prepare(scene, true);
    require(shared->copyCount() == 1, "a copy that leaves the scene leaves the state");
    // An SDF layer inside another marks the state it draws for good.
    auto inner = std::make_shared<ipr::SDFLayer>();
    container->addSublayer(inner);
    prepare();
    states.prepare(scene, true);
    require(states.sharedState(*inner)->nested() && !shared->nested(), "the inner layer's state is nested");
}

// `countSDFElementLayers`: traverses sublayers, skipping subtrees whose opacity is zero.
static void elementCountSkipsTransparentSubtrees() {
    auto field = std::make_shared<ipr::SDFLayer>();
    auto group = std::make_shared<ipr::Layer>();
    group->addSublayer(std::make_shared<ipr::SDFElementLayer>());
    group->addSublayer(std::make_shared<ipr::SDFElementLayer>());
    field->addSublayer(group);
    auto hidden = std::make_shared<ipr::SDFElementLayer>();
    hidden->setOpacity(0);
    field->addSublayer(hidden);
    require(countSDFElementLayers(*field) == 2, "two visible elements");
    group->setOpacity(0);
    require(countSDFElementLayers(*field) == 0, "a transparent group hides its elements");
}

static void sdfGroupOpacityUsesPreparedChildren() {
    auto root = std::make_shared<ipr::Layer>();
    auto parent = std::make_shared<ipr::Layer>();
    auto field = std::make_shared<ipr::SDFLayer>();
    field->setEffect(ipr::SDFKeyFillHighlightEffect{});
    auto first = std::make_shared<ipr::SDFElementLayer>();
    auto second = std::make_shared<ipr::SDFElementLayer>();
    first->setBounds({0, 0, 100, 50});
    second->setBounds({0, 0, 80, 40});
    field->addSublayer(first);
    field->addSublayer(second);
    parent->addSublayer(field);
    root->addSublayer(parent);
    SceneSnapshot scene;
    const auto retains = [&] {
        scene.beginFrame();
        scene.prepareLayers(
            root, [](const auto &) { return ProjectionBounds{}; }, [](const auto &, const auto &) {}
        );
        scene.updateComposition(0);
        return scene.retainsSDFEffectForOpacity(scene.nodeID(field));
    };
    require(!retains(), "opaque two-child field does not retain for opacity");
    parent->setOpacity(0.4);
    require(retains(), "inherited opacity retains two prepared SDF children");
    second->setOpacity(0);
    require(!retains(), "zero-opacity prepared child does not contribute");
    second->setOpacity(0.001);
    require(!retains(), "8-bit quantized opacity zero does not contribute");
    second->setOpacity(0.002);
    require(retains(), "8-bit quantized opacity 1 contributes");
    second->setOpacity(1);
    second->setBounds({0, 0, 0, 40});
    require(!retains(), "empty element domain does not contribute");
    second->setBounds({0, 0, 80, 40});
    second->setCompositesInParent(false);
    require(!retains(), "source-only child does not contribute");
    second->setCompositesInParent(true);
    auto group = std::make_shared<ipr::Layer>();
    group->addSublayer(first);
    group->addSublayer(second);
    field->addSublayer(group);
    require(retains(), "ordinary container is removed before prepared child counting");
    group->setOpacity(0.5);
    require(!retains(), "a retained wrapper contributes one node regardless of its two leaves");
    group->setOpacity(1);
    first->removeFromSuperlayer();
    group->removeFromSuperlayer();
    field->addSublayer(first);
    auto empty = std::make_shared<ipr::Layer>();
    empty->setBounds({0, 0, 100, 100});
    field->addSublayer(empty);
    require(!retains(), "empty ordinary wrapper contributes no prepared content");
    empty->removeFromSuperlayer();
    field->addSublayer(second);

    class SourceFilter final : public ipr::Filter {
        public:
        std::shared_ptr<ipr::Layer> source;

        std::vector<std::shared_ptr<ipr::Layer>> sourceLayers() const override {
            return {source};
        }
    };

    auto sourceFilter = std::make_shared<SourceFilter>();
    sourceFilter->source = second;
    field->setFilters({sourceFilter});
    require(!retains(), "direct field filter-source child is excluded from the count");
    field->setFilters({});
    parent->setOpacity(0.999);
    require(!retains(), "8-bit quantized opacity 255 does not request a group");
    parent->setOpacity(0.998);
    require(retains(), "8-bit quantized opacity 254 requests a group");
}

static void surfaceCacheReleaseCallbackRecyclesReplacedAndEvictedSurfaces() {
    SurfaceRegistry registry;
    const auto makeSurface = [&](int tag, uint64_t bytes) {
        SurfaceDescription description;
        description.requestedWidth = description.allocatedWidth = 64;
        description.requestedHeight = description.allocatedHeight = 64;
        description.lifetime = SurfaceLifetime::persistent;
        auto cached = std::make_shared<CachedSurface>();
        cached->bytes = bytes;
        cached->surface = registry.add(description, std::make_shared<int>(tag));
        return cached;
    };

    SurfaceCache cache;
    std::vector<const void *> released;
    cache.setReleaseCallback([&](const SurfaceRef &surface) {
        released.push_back(surface ? surface->backendObject() : nullptr);
    });

    cache.setUpdateSeed(1);
    auto first = makeSurface(1, 1024);
    const void *firstObject = first->surface->backendObject();
    auto *itemA = cache.cacheFetch(10, 1);
    cache.cacheSetSurface(*itemA, first);

    // Replacing in the same update seed must not recycle a surface drawn in this update.
    auto sameFrame = makeSurface(2, 1024);
    const void *sameFrameObject = sameFrame->surface->backendObject();
    cache.cacheSetSurface(*itemA, sameFrame);
    require(released.empty(), "same-seed replacement does not recycle surface used in this frame");

    // Sharing a surface with a second item defers recycling until both items drop it.
    auto shared = makeSurface(3, 1024);
    const void *sharedObject = shared->surface->backendObject();
    auto *itemB = cache.cacheFetch(20, 1);
    cache.cacheSetSurface(*itemB, shared);
    auto *itemC = cache.cacheFetch(30, 1);
    cache.cacheSetSurface(*itemC, shared);

    // Next frame: advancing version on itemA recycles `sameFrameObject`.
    cache.setUpdateSeed(2);
    cache.cacheFetch(10, 2);
    require(
        released.size() == 1 && released[0] == sameFrameObject,
        "version change recycles surface from a previous update"
    );

    // Dropping only one of two items sharing `sharedObject` does not recycle it yet.
    cache.cacheFetch(20, 2);
    require(released.size() == 1, "shared surface stays live while another item holds it");

    // Collecting the remaining stale holder recycles `sharedObject`.
    cache.setUpdateSeed(40);
    cache.collect(false);
    require(
        released.size() == 2 && released[1] == sharedObject && firstObject != sharedObject,
        "collecting the last holder recycles the shared surface"
    );
}

int main() {
    try {
        eligibilityNeedsTwoCopiesAndFourRestedUpdates();
        changesResetTheHistory();
        nestedAndOversizedStatesAreNotEligible();
        copiesKeepTheLargestPadding();
        surfaceCacheReusesUnderTranslation();
        surfaceCacheBudgetAndCollection();
        retainedSurfaceRegionAndPlacement();
        portalCopiesJoinTheSourceState();
        elementCountSkipsTransparentSubtrees();
        sdfGroupOpacityUsesPreparedChildren();
        surfaceCacheReleaseCallbackRecyclesReplacedAndEvictedSurfaces();
        std::cout << "SDF state tests passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
