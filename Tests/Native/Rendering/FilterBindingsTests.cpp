//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FilterBindings.h"
#include "Rendering/RasterCache.h"
#include "Rendering/SceneSnapshot.h"
#include "Scene/SDFLayer.h"
#include "Scene/GlassForegroundFilter.h"
#include <vector>

#include "Support/TestSupport.h"

using namespace ipr::rendering;

namespace {

struct Scene {
    std::shared_ptr<ipr::Layer> root = std::make_shared<ipr::Layer>();
    std::shared_ptr<ipr::Layer> consumer = std::make_shared<ipr::Layer>();
    std::shared_ptr<ipr::SDFLayer> shape = std::make_shared<ipr::SDFLayer>();
    std::shared_ptr<ipr::SDFLayer> stranger = std::make_shared<ipr::SDFLayer>();
    std::shared_ptr<ipr::GlassForegroundFilter> foreground = std::make_shared<ipr::GlassForegroundFilter>();
    std::shared_ptr<ipr::GlassForegroundFilter> stray = std::make_shared<ipr::GlassForegroundFilter>();
    SceneSnapshot snapshot;

    Scene() {
        root->setBounds({0, 0, 100, 100});
        consumer->setFrame({10, 10, 50, 50});
        shape->setFrame({0, 0, 20, 20});
        stranger->setFrame({70, 70, 20, 20});
        root->addSublayer(consumer);
        root->addSublayer(stranger);
        consumer->addSublayer(shape);
        foreground->setShape(shape);
        stray->setShape(stranger);   // a sibling subtree: not a descendant of the consumer
        consumer->setFilters({foreground, stray});
        snapshot.beginFrame();
        snapshot.prepareLayers(root, [](const auto &) { return ProjectionBounds{}; }, [](const auto &, const auto &) {});
        snapshot.updateComposition();
    }
};

void acceptedAndRejectedBindings() {
    Scene scene;
    FilterBindings bindings;
    std::vector<BindingStatus> rejected;
    bindings.build(scene.snapshot, [&](const SceneSnapshot::FilterSource &binding, BindingStatus status) {
        CHECK(binding.consumer == scene.consumer);
        CHECK(binding.filter == scene.stray);
        rejected.push_back(status);
    });
    CHECK(rejected.empty());
    CHECK(bindings.isSource(scene.shape));
    CHECK(bindings.isSource(scene.stranger));
    CHECK_FALSE(bindings.isSource(scene.consumer));
    CHECK_EQUAL(bindings.uses().at(scene.shape).size(), 1u);
    CHECK(bindings.binds(scene.foreground, scene.consumer, scene.shape));
    CHECK_FALSE(bindings.binds(scene.stray, scene.consumer, scene.shape));
    CHECK_FALSE(bindings.binds(scene.foreground, scene.root, scene.shape));
    CHECK(bindings.binds(scene.stray, scene.consumer, scene.stranger));
    CHECK_EQUAL(bindings.uses().size(), 2u);
    bindings.clear();
    CHECK_FALSE(bindings.isSource(scene.shape));
}

void rasterCacheEligibility() {
    Scene scene;
    scene.snapshot.prepareRasterCaching(true, {});
    const auto root = scene.snapshot.nodeID(scene.root);
    const auto consumer = scene.snapshot.nodeID(scene.consumer);
    const auto stranger = scene.snapshot.nodeID(scene.stranger);
    CHECK(scene.snapshot.rasterCacheState(root).eligible);
    // An SDF field is retained by its element group only, not as a
    // raster of its own; it stays reusable inside one.
    CHECK_FALSE(scene.snapshot.rasterCacheState(stranger).eligible);
    CHECK(scene.snapshot.rasterCacheState(stranger).reusable);
    CHECK_FALSE(scene.snapshot.rasterCacheState(consumer).eligible);
    scene.snapshot.inheritRasterCacheEligibility(root, consumer, false);
    CHECK(scene.snapshot.rasterCacheState(root).eligible);
    scene.snapshot.inheritRasterCacheEligibility(root, stranger, false);
    CHECK(scene.snapshot.rasterCacheState(root).eligible);
    scene.snapshot.inheritRasterCacheEligibility(root, stranger, true);
    CHECK_FALSE(scene.snapshot.rasterCacheState(root).eligible);
    scene.snapshot.prepareRasterCaching(true, {});
    scene.snapshot.markRasterCacheIneligible(consumer);
    CHECK_FALSE(scene.snapshot.rasterCacheState(consumer).eligible);
    scene.snapshot.inheritRasterCacheEligibility(root, consumer, false);
    CHECK_FALSE(scene.snapshot.rasterCacheState(root).eligible);
    const RasterCacheKey key{1, {0, 0, 10, 10, true}, 2};
    RasterCacheKey other = key;
    CHECK(key == other);
    other.routingSignature = 1;
    CHECK_FALSE(key == other);
    CHECK(keyDifference(key, other) == RasterCacheMiss::routing);
    other.revision += 1;
    CHECK(keyDifference(key, other) == RasterCacheMiss::revision);
}

void closedReferencesAndExternalReaders() {
    Scene scene;
    const auto prepare = [&] {
        scene.snapshot.beginFrame();
        scene.snapshot.prepareLayers(
            scene.root, [](const auto &) { return ProjectionBounds{}; }, [](const auto &, const auto &) {}
        );
        scene.snapshot.updateComposition();
        scene.snapshot.prepareRasterCaching(true, {});
    };
    scene.consumer->setFilters({scene.foreground});
    prepare();
    CHECK(scene.snapshot.rasterCacheState(scene.snapshot.nodeID(scene.consumer)).eligible);
    auto outside = std::make_shared<ipr::Layer>();
    auto reader = std::make_shared<ipr::GlassForegroundFilter>();
    reader->setShape(scene.shape);
    outside->setFilters({reader});
    scene.root->addSublayer(outside);
    prepare();
    CHECK_FALSE(scene.snapshot.rasterCacheState(scene.snapshot.nodeID(scene.consumer)).eligible);
    CHECK(scene.snapshot.rasterCacheState(scene.snapshot.nodeID(scene.root)).eligible);
    outside->setOpacity(0);
    scene.snapshot.updateComposition(0);
    scene.snapshot.prepareRasterCaching(true, {});
    CHECK_FALSE(scene.snapshot.composition().nodes[scene.snapshot.nodeID(outside)].live);
    CHECK(scene.snapshot.rasterCacheState(scene.snapshot.nodeID(scene.consumer)).eligible);
    scene.snapshot.markRasterCacheIneligible(scene.snapshot.nodeID(scene.shape));
    scene.snapshot.inheritRasterCacheEligibility(
        scene.snapshot.nodeID(scene.consumer), scene.snapshot.nodeID(scene.shape), false
    );
    CHECK_FALSE(scene.snapshot.rasterCacheState(scene.snapshot.nodeID(scene.consumer)).reusable);
    scene.snapshot.inheritRasterCacheEligibility(
        scene.snapshot.nodeID(scene.root), scene.snapshot.nodeID(scene.consumer), false
    );
    CHECK_FALSE(scene.snapshot.rasterCacheState(scene.snapshot.nodeID(scene.root)).eligible);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"acceptedAndRejectedBindings", acceptedAndRejectedBindings},
        {"rasterCacheEligibility", rasterCacheEligibility},
        {"closedReferencesAndExternalReaders", closedReferencesAndExternalReaders},
    });
}
