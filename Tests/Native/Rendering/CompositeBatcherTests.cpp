//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/CompositeBatcher.h"
#include "Rendering/Shadow/ShadowDraw.h"
#include "Support/TestSupport.h"

using namespace ipr::rendering;

namespace {

SurfaceRef makeSurface(SurfaceRegistry &registry, std::shared_ptr<void> object) {
    SurfaceDescription description;
    description.requestedWidth = 16;
    description.requestedHeight = 16;
    description.allocatedWidth = 64;
    description.allocatedHeight = 64;
    return registry.add(description, std::move(object));
}

std::shared_ptr<RenderContent> entry(SurfaceRef surface, ipr::Rect frame) {
    auto content = std::make_shared<RenderContent>();
    content->surface = std::move(surface);
    content->frame = frame;
    content->opacity = 1;
    return content;
}

// Batches compare the surface's backend object: two references to one texture share a draw, two
// textures do not.
void batchesShareTheBackendObject() {
    SurfaceRegistry registry;
    auto texture = std::make_shared<int>(1);
    const SurfaceRef first = makeSurface(registry, texture);
    const SurfaceRef second = makeSurface(registry, texture);
    const SurfaceRef other = makeSurface(registry, std::make_shared<int>(2));
    CompositeBatcher batcher;
    batcher.append(entry(first, {0, 0, 10, 10}));
    batcher.append(entry(second, {20, 0, 10, 10}));
    batcher.append(entry(other, {40, 0, 10, 10}));
    CHECK(batcher.batches().size() == 2);
    CHECK(batcher.batches()[0].items.size() == 2);
    CHECK(batcher.batches()[0].key.texture == texture.get());
}

// A solid fill names no surface; an opaque solid at full opacity draws `Plain` without blending,
// and a translucent one blends, in its own batch.
void solidFillsAndOpacity() {
    CompositeBatcher batcher;
    auto solid = std::make_shared<RenderContent>();
    solid->frame = {0, 0, 10, 10};
    solid->solidColor = std::array<double, 4>{1, 0, 0, 1};
    solid->opacity = 1;
    auto translucent = std::make_shared<RenderContent>(*solid);
    translucent->frame = {20, 0, 10, 10};
    translucent->opacity = 0.5;
    batcher.append(solid);
    batcher.append(translucent);
    CHECK(batcher.batches().size() == 2);
    const auto &opaque = batcher.batches()[0].key;
    CHECK(opaque.solid && opaque.texture == nullptr);
    CHECK(opaque.opaque && opaque.variant == CompositeVariant::Plain);
    CHECK(!batcher.batches()[1].key.opaque);
}

// A shadow mesh is drawn for one entry's geometry: its entries never share a batch.
void shadowMeshesKeepTheirEntry() {
    SurfaceRegistry registry;
    const SurfaceRef surface = makeSurface(registry, std::make_shared<int>(1));
    auto mesh = std::make_shared<ShadowDraw>();
    mesh->indices = {0, 1, 2};
    CompositeBatcher batcher;
    auto a = entry(surface, {0, 0, 10, 10});
    auto b = entry(surface, {20, 0, 10, 10});
    a->shadowDraw = mesh;
    b->shadowDraw = mesh;
    batcher.append(a);
    batcher.append(b);
    CHECK(batcher.batches().size() == 2);
    CHECK(batcher.batches()[0].key.shadowMeshEntry == a.get());
    CHECK(batcher.batches()[1].key.shadowMeshEntry == b.get());
}

// `takeRun` moves the batches in draw order into the storage with the entry counts and leaves the
// batcher empty.
void takeRunMovesBatchesAndCounts() {
    SurfaceRegistry registry;
    const SurfaceRef surface = makeSurface(registry, std::make_shared<int>(1));
    CompositeBatcher batcher;
    auto solid = std::make_shared<RenderContent>();
    solid->frame = {0, 0, 10, 10};
    solid->solidColor = std::array<double, 4>{0, 0, 1, 1};
    batcher.append(solid);
    batcher.append(entry(surface, {0, 0, 10, 10}));
    // A run's batches go to the end of the storage it is taken into, after any earlier run's.
    std::vector<CompositeBatch> storage(1);
    CompositeRun run;
    batcher.takeRun(run, storage);
    CHECK(run.firstBatch == 1 && run.batchCount == 2 && storage.size() == 3);
    const auto batches = compositeRunBatches(storage, run);
    CHECK(batches.size() == 2);
    CHECK(batches[0].key.solid && !batches[1].key.solid);
    CHECK(batches[1].items.front()->surface == surface);
    CHECK(run.solidEntries == 1 && run.splitEntries == 0);
    CHECK(batcher.batches().empty());
    CompositeRun next;
    batcher.takeRun(next, storage);
    CHECK(next.firstBatch == 3 && next.batchCount == 0 && next.solidEntries == 0);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"batchesShareTheBackendObject", batchesShareTheBackendObject},
        {"solidFillsAndOpacity", solidFillsAndOpacity},
        {"shadowMeshesKeepTheirEntry", shadowMeshesKeepTheirEntry},
        {"takeRunMovesBatchesAndCounts", takeRunMovesBatchesAndCounts},
    });
}
