//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/SurfaceRegistry.h"
#include "Support/TestSupport.h"

using namespace ipr::rendering;

namespace {

SurfaceDescription description(SurfaceLifetime lifetime, size_t width = 64, size_t height = 32) {
    SurfaceDescription result;
    result.requestedWidth = width;
    result.requestedHeight = height;
    result.allocatedWidth = normalizedTextureDimension(width);
    result.allocatedHeight = normalizedTextureDimension(height);
    result.format = ipr::PixelFormat::BGRA8Unorm;
    result.lifetime = lifetime;
    return result;
}

// A surface resolves while referenced; its last reference frees the identity and releases the native
// object, and the identity never resolves again even when its index is reused.
void identitiesFollowReferences() {
    SurfaceRegistry registry;
    int released = 0;
    std::shared_ptr<void> native(new int(7), [&released](void *object) {
        delete static_cast<int *>(object);
        released += 1;
    });
    SurfaceRef surface = registry.add(description(SurfaceLifetime::frame), native);
    native.reset();
    const SurfaceID id = surface->id();
    CHECK(id.isValid());
    CHECK(registry.find(id) == surface);
    CHECK(*static_cast<int *>(surface->backendObject()) == 7);
    CHECK(registry.liveCount() == 1);
    SurfaceRef copy = surface;
    surface.reset();
    CHECK(registry.find(id) == copy);
    CHECK(released == 0);
    copy.reset();
    CHECK(released == 1);
    CHECK(registry.find(id) == nullptr);
    CHECK(registry.liveCount() == 0);
    SurfaceRef reused = registry.add(description(SurfaceLifetime::external), nullptr);
    CHECK(reused->id().index == id.index);
    CHECK(reused->id().generation != id.generation);
    CHECK(registry.find(id) == nullptr);
    CHECK(SurfaceID{}.isValid() == false);
    CHECK(registry.find(SurfaceID{}) == nullptr);
}

// Withdrawing an identity stops it resolving without releasing the referenced surface.
void removeWithdrawsTheIdentity() {
    SurfaceRegistry registry;
    SurfaceRef surface = registry.add(description(SurfaceLifetime::persistent), nullptr);
    registry.remove(surface->id());
    CHECK(registry.find(surface->id()) == nullptr);
    CHECK(surface->description().allocatedWidth == 64);
    CHECK(registry.liveCount() == 1);
}

// A cache taking a pooled surface makes it persistent; frame end counts the frame surfaces still held.
void lifetimesAreCounted() {
    SurfaceRegistry registry;
    SurfaceRef pooled = registry.add(description(SurfaceLifetime::frame, 100, 10), nullptr);
    SurfaceRef cached = registry.add(description(SurfaceLifetime::frame), nullptr);
    CHECK(registry.endFrame() == 2);
    registry.setLifetime(cached, SurfaceLifetime::persistent);
    CHECK(cached->description().lifetime == SurfaceLifetime::persistent);
    CHECK(registry.liveCount(SurfaceLifetime::persistent) == 1);
    CHECK(registry.endFrame() == 1);
    CHECK(pooled->description().allocatedWidth == 128 && pooled->description().allocatedHeight == 64);
}

// A reference may outlive its registry.
void referencesOutliveTheRegistry() {
    SurfaceRef surface;
    {
        SurfaceRegistry registry;
        surface = registry.add(description(SurfaceLifetime::external), nullptr);
    }
    CHECK(surface->id().isValid());
    surface.reset();
}

void allocationGrid() {
    CHECK(normalizedTextureDimension(0) == 0);
    CHECK(normalizedTextureDimension(1) == 64);
    CHECK(normalizedTextureDimension(64) == 64);
    CHECK(normalizedTextureDimension(65) == 128);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"identitiesFollowReferences", identitiesFollowReferences},
        {"removeWithdrawsTheIdentity", removeWithdrawsTheIdentity},
        {"lifetimesAreCounted", lifetimesAreCounted},
        {"referencesOutliveTheRegistry", referencesOutliveTheRegistry},
        {"allocationGrid", allocationGrid},
    });
}
